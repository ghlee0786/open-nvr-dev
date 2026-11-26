#include "package.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>

#include <kcrypto/kcrypto.h>
#include <kcrypto/secret_bytes.hpp>

#include "nvrcore/encoding.h"
#include "nvrcore/uuid.h"
#include "nvrstore/verify.h"

namespace nvr::exporter {

namespace fs = std::filesystem;
using nlohmann::json;
using nvr::store::BlockReader;
using nvr::store::BlockWriter;
using nvr::store::DataKey;
using nvr::store::ReadStatus;
using nvr::store::Record;
using nvr::store::RecordType;

namespace {

constexpr kc_suite kSuite = KC_SUITE_ARIA256_GCM;
constexpr size_t kKeySize = 32, kSaltSize = 16, kNonceSize = 12;
constexpr uint32_t kPbkdf2Iter = 600'000;
constexpr std::string_view kManifestLabel = "nvr-export-manifest/2";

std::string toUtf8(const fs::path& p) {
  const auto u = p.u8string();
  return {u.begin(), u.end()};
}

void kcCheck(kc_rc rc, const char* what) {
  if (rc != KC_OK) throw std::runtime_error(std::string(what) + " 실패: " + kc_last_error());
}

std::vector<uint8_t> readFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw PackageError("bad_package", "파일을 열 수 없다: " + toUtf8(p));
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void writeFile(const fs::path& p, const std::string& s) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out << s;
  if (!out.flush()) throw std::runtime_error("파일을 쓸 수 없다: " + toUtf8(p));
}

std::string sha256Hex(const std::vector<uint8_t>& bytes) {
  uint8_t d[32];
  kcCheck(kc_sha256(bytes.data(), bytes.size(), d), "kc_sha256");
  return nvr::hexEncode(d);
}

std::string aadOf(const std::string& export_id) { return "nvr-export-key/2/" + export_id; }

kcrypto::SecretBytes passwordKey(std::string_view pw, const std::vector<uint8_t>& salt, uint32_t iter) {
  kcrypto::SecretBytes k(kKeySize);
  kcCheck(kc_pbkdf2_sha256(reinterpret_cast<const uint8_t*>(pw.data()), pw.size(), salt.data(), salt.size(), iter,
                           k.data(), k.size()),
          "kc_pbkdf2_sha256");
  return k;
}

// manifest_tag 를 뺀 export.json 의 HMAC(정렬된 키 · 공백 없는 dump — 쓰는 쪽과 읽는 쪽이 같은 바이트를 만든다).
std::string manifestTag(const DataKey& key, const nvr::Uuid& export_id, json manifest) {
  manifest.erase("manifest_tag");
  kcrypto::SecretBytes mk(32);
  kcCheck(kc_kbkdf_hmac_sha256(key.dek.data(), key.dek.size(), reinterpret_cast<const uint8_t*>(kManifestLabel.data()),
                               kManifestLabel.size(), export_id.bytes.data(), export_id.bytes.size(), mk.data(),
                               mk.size()),
          "kc_kbkdf_hmac_sha256");
  const std::string body = manifest.dump();
  uint8_t mac[32];
  kcCheck(kc_hmac_sha256(mk.data(), mk.size(), reinterpret_cast<const uint8_t*>(body.data()), body.size(), mac),
          "kc_hmac_sha256");
  return nvr::hexEncode(mac);
}

// ---- 비밀번호 규칙(서버 auth::passwordPolicy 와 같은 판정)

std::u32string codepoints(std::string_view s) {
  std::u32string out;
  for (size_t i = 0; i < s.size();) {
    const auto c = static_cast<unsigned char>(s[i]);
    const int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    char32_t cp = n == 1 ? c : c & (0x3f >> (n - 1));
    for (int k = 1; k < n && i + k < s.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3f);
    out.push_back(cp);
    i += static_cast<size_t>(n);
  }
  return out;
}

char32_t lowerAscii(char32_t c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
bool isDigit(char32_t c) { return c >= '0' && c <= '9'; }
bool isAlpha(char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool sequential3(char32_t a, char32_t b, char32_t c) {
  a = lowerAscii(a), b = lowerAscii(b), c = lowerAscii(c);
  const bool same_kind = (isDigit(a) && isDigit(b) && isDigit(c)) || (isAlpha(a) && isAlpha(b) && isAlpha(c));
  if (same_kind && ((b == a + 1 && c == b + 1) || (b + 1 == a && c + 1 == b))) return true;
  // 키보드 가로 줄(정방향 · 역방향)
  static const std::u32string kRows[] = {U"1234567890", U"qwertyuiop", U"asdfghjkl", U"zxcvbnm"};
  const std::u32string fwd{a, b, c}, back{c, b, a};
  for (const auto& row : kRows)
    if (row.find(fwd) != std::u32string::npos || row.find(back) != std::u32string::npos) return true;
  return false;
}

// SEG_BEGIN payload → SegmentInfo(start_us 는 출력 세그먼트의 첫 프레임으로 바꾼다).
std::optional<nvr::store::SegmentInfo> segmentInfoOf(const Record& rec) {
  const auto j = json::parse(rec.payload.begin(), rec.payload.end(), nullptr, false);
  if (!j.is_object()) return std::nullopt;
  try {
    nvr::store::SegmentInfo s;
    s.codec = nvr::codecFromName(j.value("codec", std::string()));
    s.width = j.value("width", 0);
    s.height = j.value("height", 0);
    s.fps = j.value("fps", 0.0);
    s.kind = j.value("kind", uint8_t{1});
    auto params = nvr::base64Decode(j.value("params", std::string()));
    if (!params) return std::nullopt;
    s.params = std::move(*params);
    return s;
  } catch (const json::exception&) {
    return std::nullopt;
  }
}

struct WrittenFile {
  fs::path path;
  std::string camera;
  int64_t from_us = 0, to_us = 0;
};

// 원본 하나를 다시 쓴다. 범위 안 프레임이 없으면 nullopt(파일을 만들지 않는다).
std::optional<WrittenFile> rewrite(const fs::path& src, const nvr::store::KeyResolver& resolver,
                                   const std::shared_ptr<const DataKey>& export_key, const nvr::Uuid& export_id,
                                   const fs::path& out, int64_t from_us, int64_t to_us) {
  auto reader = BlockReader::open(src, resolver);
  const auto& sh = reader->header();
  std::unique_ptr<BlockWriter> w;
  std::optional<nvr::store::SegmentInfo> seg;  // 원본의 열린 세그먼트
  WrittenFile wf;
  wf.path = out;
  wf.camera = sh.camera.str();
  Record rec;
  for (;;) {
    const ReadStatus st = reader->nextRecord(rec);
    if (st == ReadStatus::AuthFailed || st == ReadStatus::Downgrade) continue;  // 인증된 레코드만 옮긴다
    if (st != ReadStatus::Ok) break;
    if (rec.type == RecordType::SegBegin || rec.type == RecordType::SegEnd) {
      if (w && w->inSegment()) w->endSegment();
      seg = rec.type == RecordType::SegBegin ? segmentInfoOf(rec) : std::nullopt;
      continue;
    }
    if (rec.type != RecordType::Frame || !seg) continue;
    if (rec.ts_us < from_us || rec.ts_us >= to_us) continue;
    const bool key = (rec.flags & nvr::store::kFlagKey) != 0;
    if (!w || !w->inSegment()) {
      if (rec.track != nvr::Track::Video || !key) continue;  // 출력 세그먼트는 키프레임에서 연다
      if (!w) {
        nvr::store::FileHeaderInfo h;
        h.camera = sh.camera;
        h.node = sh.node;
        h.ref = export_id;
        h.file_id = 0;
        h.created_us = rec.ts_us;
        h.stream = sh.stream;
        h.kind = nvr::store::FileKind::Export;
        w = BlockWriter::create(out, h, export_key);
        wf.from_us = rec.ts_us;
      }
      auto info = *seg;
      info.start_us = rec.ts_us;
      w->beginSegment(info);
    }
    nvr::Frame f;
    f.ts_us = rec.ts_us;
    f.key = key;
    f.codec = rec.codec;
    f.track = rec.track;
    f.discontinuity = (rec.flags & nvr::store::kFlagDiscontinuity) != 0;
    f.clock_unsynced = (rec.flags & nvr::store::kFlagClockUnsynced) != 0;
    f.data = std::move(rec.payload);
    w->writeFrame(f);
    wf.to_us = std::max(wf.to_us, rec.ts_us);
  }
  if (!w) return std::nullopt;
  w->close(nvr::store::CloseReason::Stop);
  return wf;
}

}  // namespace

std::vector<std::string> exportPasswordViolations(std::string_view pw) {
  const auto cp = codepoints(pw);
  bool upper = false, lower = false, digit = false, special = false;
  for (char32_t c : cp) {
    if (c >= 'A' && c <= 'Z')
      upper = true;
    else if (c >= 'a' && c <= 'z')
      lower = true;
    else if (isDigit(c))
      digit = true;
    else if (c > 0x20 && c < 0x7f)  // 공백을 뺀 인쇄 가능 기호
      special = true;
  }
  std::vector<std::string> v;
  if (cp.size() < 9 || cp.size() > 64) v.push_back("length");
  if (!upper) v.push_back("upper");
  if (!lower) v.push_back("lower");
  if (!digit) v.push_back("digit");
  if (!special) v.push_back("special");
  bool repeat = false, sequence = false;
  for (size_t i = 0; i + 2 < cp.size(); ++i) {
    repeat = repeat || (cp[i] == cp[i + 1] && cp[i] == cp[i + 2]);
    sequence = sequence || sequential3(cp[i], cp[i + 1], cp[i + 2]);
  }
  if (repeat) v.push_back("repeat");
  if (sequence) v.push_back("sequence");
  return v;
}

PackageResult writePackage(const fs::path& parent, const std::vector<PackageSource>& sources,
                           const nvr::store::KeyResolver& resolver, int64_t from_us, int64_t to_us,
                           std::string_view password, const json& integrity) {
  if (auto v = exportPasswordViolations(password); !v.empty())
    throw PackageError("weak_password", "반출 비밀번호가 규칙(R8.5)을 어긴다: " + json(v).dump());

  const nvr::Uuid export_id = nvr::Uuid::generate();
  PackageResult r;
  r.export_id = export_id.str();
  r.dir = parent / r.export_id;
  fs::create_directories(parent);
  if (!fs::create_directory(r.dir)) throw std::runtime_error("패키지 폴더가 이미 있다: " + toUtf8(r.dir));
  try {
    fs::create_directory(r.dir / "files");
    // 반출 키 — 작업마다 DRBG 로 새로.
    auto key = std::make_shared<DataKey>();
    key->key_id = 0;
    key->suite = kSuite;
    key->day = 0;
    key->dek = kcrypto::SecretBytes(kKeySize);
    kcCheck(kc_random(key->dek.data(), key->dek.size()), "kc_random");

    json files = json::array();
    std::set<std::string> cameras;
    int64_t first_us = 0, last_us = 0;
    int n = 0;
    for (const auto& s : sources) {
      const std::string name = "files/" + std::to_string(n + 1) + ".nvb";
      auto wf = rewrite(s.path, resolver, key, export_id, r.dir / fs::path(name), from_us, to_us);
      if (!wf) continue;
      ++n;
      cameras.insert(wf->camera);
      if (n == 1 || wf->from_us < first_us) first_us = wf->from_us;
      last_us = std::max(last_us, wf->to_us);
      files.push_back({{"n", n},
                       {"name", name},
                       {"camera", wf->camera},
                       {"from_us", wf->from_us},
                       {"to_us", wf->to_us},
                       {"sha256", sha256Hex(readFile(wf->path))}});
    }
    if (n == 0) throw std::runtime_error("범위 안에 키프레임이 없어 내보낼 것이 없다");

    // export.key — 비밀번호로 유도한 키로 반출 키를 감싼다.
    std::vector<uint8_t> salt(kSaltSize), nonce(kNonceSize), wrapped(kKeySize + 16);
    kcCheck(kc_random(salt.data(), salt.size()), "kc_random");
    kcCheck(kc_random(nonce.data(), nonce.size()), "kc_random");
    {
      const auto pk = passwordKey(password, salt, kPbkdf2Iter);
      const std::string aad = aadOf(r.export_id);
      kcCheck(kc_aead_encrypt(kSuite, pk.data(), nonce.data(), reinterpret_cast<const uint8_t*>(aad.data()), aad.size(),
                              key->dek.data(), kKeySize, wrapped.data(), wrapped.data() + kKeySize),
              "kc_aead_encrypt");
    }
    const json key_file{{"v", 2},
                        {"suite", static_cast<int>(kSuite)},
                        {"kdf", {{"alg", "pbkdf2-sha256"}, {"iter", kPbkdf2Iter}, {"salt", nvr::base64Encode(salt)}}},
                        {"nonce", nvr::base64Encode(nonce)},
                        {"wrapped", nvr::base64Encode(wrapped)}};
    writeFile(r.dir / "export.key", key_file.dump(2) + "\n");

    // 요청 구간을 주지 않았으면(끝없는 범위) 실제로 담은 구간을 적는다.
    r.manifest = {{"v", 2},
                  {"export_id", r.export_id},
                  {"cameras", std::vector<std::string>(cameras.begin(), cameras.end())},
                  {"from_us", from_us == std::numeric_limits<int64_t>::min() ? first_us : from_us},
                  {"to_us", to_us == std::numeric_limits<int64_t>::max() ? last_us + 1 : to_us},
                  {"files", files},
                  {"integrity", integrity}};
    r.manifest["manifest_tag"] = manifestTag(*key, export_id, r.manifest);
    writeFile(r.dir / "export.json", r.manifest.dump(2) + "\n");
  } catch (...) {
    std::error_code ec;
    fs::remove_all(r.dir, ec);  // 반쯤 만든 패키지를 남기지 않는다
    throw;
  }
  return r;
}

nvr::store::KeyResolver OpenedPackage::resolver() const {
  auto k = key;
  return [k](uint64_t id) -> std::shared_ptr<const DataKey> { return id == 0 ? k : nullptr; };
}

OpenedPackage openPackage(const fs::path& dir, std::string_view password) {
  auto parse = [&](const char* name) {
    const auto b = readFile(dir / name);
    auto j = json::parse(b.begin(), b.end(), nullptr, false);
    if (!j.is_object() || j.value("v", 0) != 2) throw PackageError("bad_package", std::string(name) + " 형식이 틀리다");
    return j;
  };
  OpenedPackage p;
  p.manifest = parse("export.json");
  const json kf = parse("export.key");
  p.export_id = p.manifest.value("export_id", std::string());
  const auto id = nvr::Uuid::parse(p.export_id);
  if (!id) throw PackageError("bad_package", "export.json 의 export_id 가 UUID 가 아니다");

  std::vector<uint8_t> salt, nonce, wrapped;
  uint32_t iter = 0;
  try {
    if (kf.at("suite").get<int>() != static_cast<int>(kSuite) || kf.at("kdf").at("alg") != "pbkdf2-sha256")
      throw PackageError("bad_package", "export.key 의 suite · kdf 를 모른다");
    iter = kf.at("kdf").at("iter").get<uint32_t>();
    salt = nvr::base64Decode(kf.at("kdf").at("salt").get<std::string>()).value_or(std::vector<uint8_t>{});
    nonce = nvr::base64Decode(kf.at("nonce").get<std::string>()).value_or(std::vector<uint8_t>{});
    wrapped = nvr::base64Decode(kf.at("wrapped").get<std::string>()).value_or(std::vector<uint8_t>{});
  } catch (const json::exception&) {
    throw PackageError("bad_package", "export.key 형식이 틀리다");
  }
  // 반복 횟수를 낮춘 export.key 는 받지 않는다(무차별 대입을 싸게 만드는 바꿔치기).
  if (iter < kPbkdf2Iter || salt.size() != kSaltSize || nonce.size() != kNonceSize || wrapped.size() != kKeySize + 16)
    throw PackageError("bad_package", "export.key 의 kdf · nonce · wrapped 길이가 틀리다");

  auto key = std::make_shared<DataKey>();
  key->key_id = 0;
  key->suite = kSuite;
  key->dek = kcrypto::SecretBytes(kKeySize);
  {
    const auto pk = passwordKey(password, salt, iter);
    const std::string aad = aadOf(p.export_id);
    const kc_rc rc = kc_aead_decrypt(kSuite, pk.data(), nonce.data(), reinterpret_cast<const uint8_t*>(aad.data()),
                                     aad.size(), wrapped.data(), kKeySize, key->dek.data(), wrapped.data() + kKeySize);
    // 비밀번호가 틀린 것과 export.key · export_id 를 바꾼 것은 구별할 수 없다.
    if (rc == KC_ERR_AUTH) throw PackageError("bad_password", "비밀번호가 틀리거나 export.key 가 바뀌었다");
    kcCheck(rc, "kc_aead_decrypt");
  }
  p.key = key;
  const std::string tag = p.manifest.value("manifest_tag", std::string());
  if (tag.empty() || tag != manifestTag(*key, *id, p.manifest))
    throw PackageError("tampered", "export.json 의 manifest_tag 가 맞지 않는다(목록 변조)");
  return p;
}

json verifyPackage(const fs::path& dir, std::string_view password) {
  const OpenedPackage p = openPackage(dir, password);
  const auto id = nvr::Uuid::parse(p.export_id);
  json report{{"export_id", p.export_id}, {"ok", true}};
  json jfiles = json::array();
  std::set<std::string> listed;
  auto fail = [&](json& jf, const std::string& why) {
    jf["issues"].push_back(why);
    jf["ok"] = false;
    report["ok"] = false;
  };
  const json files = p.manifest.value("files", json::array());
  if (!files.is_array() || files.empty()) {
    report["ok"] = false;
    report["issues"] = json::array({"export.json 에 파일 목록이 없다"});
  }
  for (const auto& e : files) {
    const std::string name = e.value("name", std::string());
    json jf{{"name", name}, {"ok", true}, {"issues", json::array()}};
    listed.insert(name);
    const fs::path path = dir / fs::path(std::u8string(name.begin(), name.end()));
    if (name.rfind("files/", 0) != 0 || name.find("..") != std::string::npos || !fs::is_regular_file(path)) {
      fail(jf, "파일이 없다");
      jfiles.push_back(std::move(jf));
      continue;
    }
    if (sha256Hex(readFile(path)) != e.value("sha256", std::string())) fail(jf, "sha256 이 목록과 다르다");
    const auto h = BlockReader::peekHeader(path);
    if (!h || h->kind != nvr::store::FileKind::Export || h->key_id != 0 || h->ref != *id ||
        h->camera.str() != e.value("camera", std::string()))
      fail(jf, "헤더(kind · key_id · ref_uuid · camera)가 이 패키지의 반출 파일이 아니다");
    // 레코드 복호화 · 태그 · seq · FILE_END — 재생기와 같은 리더(BlockReader + 반출 키)다.
    const auto v = nvr::store::verifyFile(path, p.resolver(), nullptr);
    jf["verdict"] = nvr::store::verdictName(v.verdict);
    jf["records"] = v.records;
    for (const auto& i : v.issues) jf["issues"].push_back(i);
    if (v.verdict != nvr::store::Verdict::Ok) fail(jf, std::string("검증 판정 ") + nvr::store::verdictName(v.verdict));
    jfiles.push_back(std::move(jf));
  }
  // 목록에 없는 파일을 끼워 넣은 것
  std::error_code ec;
  for (const auto& de : fs::directory_iterator(dir / "files", ec)) {
    const auto u = de.path().filename().u8string();
    const std::string name = "files/" + std::string(u.begin(), u.end());
    if (!listed.count(name)) {
      json jf{{"name", name}, {"ok", false}, {"issues", json::array({"목록에 없는 파일"})}};
      report["ok"] = false;
      jfiles.push_back(std::move(jf));
    }
  }
  report["files"] = std::move(jfiles);
  report["cameras"] = p.manifest.value("cameras", json::array());
  report["from_us"] = p.manifest.value("from_us", int64_t{0});
  report["to_us"] = p.manifest.value("to_us", int64_t{0});
  return report;
}

}  // namespace nvr::exporter
