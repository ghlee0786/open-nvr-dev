// nvr-export — .nvb 블록 파일을 검증 · 복호화해 MP4 로 리먹스(재인코딩 없음)하고 무결성 보고 JSON 을 쓴다.
//
//   nvr-export [--data-dir <dir> | --instance <이름>] [--audit-db <db>] [--from <us>] [--to <us>] -o <out.mp4>
//              [--report <json>] <in.nvb>...
//   nvr-export verify [--data-dir <dir> | --instance <이름>] [--audit-db <db>] [--report <json>] <in.nvb>...
//   nvr-export --mux-stdio [--out-dir <dir>]
//
// --mux-stdio 는 서버 내보내기의 격리된 하위 프로세스(PRD R22.5)다: 표준 입력 NVMX/1(서버가 복호화한 평문 액세스 유닛)을
// 받아 BEGIN_FILE 마다 <out-dir>/<name> 에 MP4 를 쓰고, 파일이 끝날 때마다 표준 출력에 한 줄 file_done {"n":…,"name":…}.
// 입력이 잘리거나 형식이 틀리거나 MP4 를 만들 수 없으면 이번에 만든 파일을 모두 지우고 1 로 끝난다. 키 · 녹화 파일은 보지 않는다.
// --data-dir 를 주지 않으면 판(nvr::Edition)의 서버 데이터 폴더를 쓴다(--instance 는 개발 판만). 다른 판의 데이터 폴더는 거부한다.
// 키는 <dir>/keys/keys.db 를 그 노드의 KWK 공급자(keys.db 의 활성 KEK 에 적힌 공급자 — Windows DPAPI 머신 범위 ·
// Linux systemd-creds)로 KeyStore::open 해서만 얻는다. 패스프레이즈를 명령줄 · 환경 변수로 받지 않는다.
// NVR_INSECURE_DEV 빌드만 test-passphrase 공급자의 패스프레이즈를 --test-passphrase-stdin 으로 표준 입력에서 받는다.
// --audit-db 는 감사 행 rec.file_close(닫힌 파일의 last_seq · FILE_END 태그)를 파일 밖 앵커로 쓴다.
// 파일은 (파일 시작 시각, file_id) 순서로, 파일 안은 seq 순서로 잇는다. 범위는 UTC 마이크로초 [from, to) 이고,
// 내보내기는 범위 안 첫 키프레임부터 시작한다. 보고 JSON 기본 경로는 <out>.report.json(verify 는 표준 출력)이다.
// 종료 코드(검증 판정): 0 = ok · ok_open · recovered(복구 파일은 경고), 3 = incomplete · tampered(내보낼 수 있는 레코드는
//   내보낸다), 1 = key_missing 또는 실패(인자 · 키 · 입출력 · 내보낼 프레임 없음 · B 프레임).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <kcrypto/kcrypto.h>
#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include "nvrcore/edition.h"
#include "nvrcore/encoding.h"
#include "nvrstore/block.h"
#include "nvrstore/keys.h"
#include "nvrstore/verify.h"

#include "nvrexport/mp4_muxer.h"
#include "nvrexport/mux_protocol.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace fs = std::filesystem;
using nvr::store::BlockReader;
using nvr::store::ReadStatus;
using nvr::store::Verdict;
using nvr::exports::ExportFrame;

namespace {

constexpr int kExitOk = 0, kExitFail = 1, kExitIntegrity = 3;

std::string toUtf8(const fs::path& p) {
  const auto u = p.u8string();
  return {u.begin(), u.end()};
}
fs::path fromUtf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

struct Options {
  bool verify_only = false;
  bool test_passphrase_stdin = false;
  fs::path data_dir, audit_db, output, report;
  std::string instance;
  int64_t from_us = std::numeric_limits<int64_t>::min();
  int64_t to_us = std::numeric_limits<int64_t>::max();
  std::vector<fs::path> inputs;
};

// 비밀번호 · 키 파일 옵션은 없다(--test-passphrase-stdin 은 개발 빌드 전용이라 싣지 않는다).
const char* const kUsage =
    "사용법: nvr-export [--data-dir <dir> | --instance <이름>] [--audit-db <db>] [--from <us>] [--to <us>] -o <out.mp4>\n"
    "                  [--report <json>] <in.nvb>...\n"
    "        nvr-export verify [--data-dir <dir> | --instance <이름>] [--audit-db <db>] [--report <json>] <in.nvb>...\n"
    "        nvr-export --mux-stdio [--out-dir <dir>]\n";

int64_t parseUs(const std::string& name, const std::string& v) {
  size_t used = 0;
  int64_t us = 0;
  try {
    us = std::stoll(v, &used);
  } catch (const std::exception&) {
    used = 0;
  }
  if (used == 0 || used != v.size()) throw std::invalid_argument(name + " 는 UTC 마이크로초 정수여야 한다: " + v);
  return us;
}

Options parseArgs(const std::vector<std::string>& args) {
  Options o;
  size_t i = 0;
  if (!args.empty() && args[0] == "verify") {
    o.verify_only = true;
    i = 1;
  }
  for (; i < args.size(); ++i) {
    const std::string& a = args[i];
    auto value = [&]() -> const std::string& {
      if (i + 1 >= args.size()) throw std::invalid_argument(a + " 에 값이 없다");
      return args[++i];
    };
    if (a == "--data-dir") o.data_dir = fromUtf8(value());
    else if (a == "--instance") o.instance = value();
    else if (a == "--audit-db") o.audit_db = fromUtf8(value());
    else if (a == "--report") o.report = fromUtf8(value());
    else if (!o.verify_only && a == "--from") o.from_us = parseUs(a, value());
    else if (!o.verify_only && a == "--to") o.to_us = parseUs(a, value());
    else if (!o.verify_only && (a == "-o" || a == "--output")) o.output = fromUtf8(value());
#ifdef NVR_INSECURE_DEV
    else if (a == "--test-passphrase-stdin") o.test_passphrase_stdin = true;
#endif
    else if (a.size() > 1 && a[0] == '-') throw std::invalid_argument("모르는 옵션: " + a);
    else o.inputs.push_back(fromUtf8(a));
  }
  // 키는 그 노드의 keys.db 에서만 연다 — 데이터 폴더를 주지 않으면 이 판의 서버 데이터 폴더다.
  const nvr::Edition& ed = nvr::Edition::current();
  if (!o.instance.empty()) {
    if (auto why = ed.rejectInstance(o.instance)) throw std::invalid_argument(*why);
    if (!o.data_dir.empty()) throw std::invalid_argument("--data-dir 와 --instance 는 함께 쓰지 않는다");
    o.data_dir = ed.defaultDataDir(o.instance);
  }
  if (o.data_dir.empty()) o.data_dir = ed.defaultDataDir();
  if (auto why = ed.rejectDataDir(o.data_dir)) throw std::invalid_argument(*why);
  if (o.inputs.empty()) throw std::invalid_argument("입력 .nvb 파일이 없다");
  if (!o.verify_only) {
    if (o.output.empty()) throw std::invalid_argument("출력 파일(-o)이 없다");
    if (o.from_us >= o.to_us) throw std::invalid_argument("--from 은 --to 보다 앞이어야 한다");
    if (o.report.empty()) o.report = fs::path(o.output).concat(".report.json");
  }
  return o;
}

// 읽기 전용 SQLite 연결(keys.db 의 메타 · 감사 DB). 서버가 쓰는 중이어도 WAL 이라 함께 읽을 수 있다.
class Db {
 public:
  explicit Db(const fs::path& path) {
    if (!fs::is_regular_file(path)) throw std::runtime_error("DB 가 없다: " + toUtf8(path));
    if (sqlite3_open_v2(toUtf8(path).c_str(), &db_, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
      const std::string msg = db_ != nullptr ? sqlite3_errmsg(db_) : "메모리 부족";
      sqlite3_close(db_);
      throw std::runtime_error("DB 를 열 수 없다: " + toUtf8(path) + " — " + msg);
    }
    sqlite3_busy_timeout(db_, 5000);
  }
  ~Db() { sqlite3_close(db_); }
  Db(const Db&) = delete;
  Db& operator=(const Db&) = delete;

  // 열마다 문자열(NULL 은 "")로 행을 돌려준다.
  std::vector<std::vector<std::string>> query(const char* sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK)
      throw std::runtime_error(std::string("DB 조회 실패: ") + sqlite3_errmsg(db_));
    std::vector<std::vector<std::string>> rows;
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
      auto& row = rows.emplace_back();
      for (int c = 0; c < sqlite3_column_count(st); ++c) {
        const auto* t = sqlite3_column_text(st, c);
        row.emplace_back(t != nullptr ? reinterpret_cast<const char*>(t) : "");
      }
    }
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) throw std::runtime_error(std::string("DB 조회 실패: ") + sqlite3_errmsg(db_));
    return rows;
  }

 private:
  sqlite3* db_ = nullptr;
};

std::unique_ptr<nvr::store::IKwkProvider> makeProvider(const std::string& name, const Options& o) {
#ifdef NVR_INSECURE_DEV
  if (name == "test-passphrase") {
    if (!o.test_passphrase_stdin)
      throw std::runtime_error("keys.db 가 test-passphrase 공급자다 — --test-passphrase-stdin 으로 표준 입력에서 받는다");
    std::string pass;
    std::getline(std::cin, pass);
    if (!pass.empty() && pass.back() == '\r') pass.pop_back();
    if (pass.empty()) throw std::runtime_error("표준 입력에 패스프레이즈가 없다");
    return nvr::store::makeTestKwkProvider(std::move(pass));
  }
#else
  (void)o;
#endif
#ifdef _WIN32
  if (name == "dpapi-machine") return nvr::store::makeDpapiKwkProvider();
#else
  if (name == "systemd-creds") return nvr::store::makeSystemdKwkProvider();
#endif
  throw std::runtime_error("keys.db 의 KWK 공급자 '" + name + "' 를 이 빌드 · 플랫폼에서 쓸 수 없다");
}

// 그 노드의 keys.db 를 서버와 같은 KWK 공급자로 연다. KeyStore::open 은 keys.db 가 없으면 새 KEK 를 만들므로 먼저 확인한다.
class Keys {
 public:
  explicit Keys(const Options& o) {
    const fs::path db = o.data_dir / "keys" / "keys.db";
    if (!fs::is_regular_file(db)) throw std::runtime_error("keys.db 가 없다: " + toUtf8(db));
    std::string node_id, provider;
    {
      Db meta(db);
      for (const auto& r : meta.query("SELECT v FROM meta WHERE k='node_id'")) node_id = r[0];
      for (const auto& r : meta.query("SELECT kwk_provider FROM kek WHERE state='active'")) provider = r[0];
    }
    if (node_id.empty() || provider.empty()) throw std::runtime_error("keys.db 에 node_id · 활성 KEK 가 없다");
    provider_ = makeProvider(provider, o);
    store_ = nvr::store::KeyStore::open(o.data_dir, *provider_, node_id);
    ring_ = std::make_unique<nvr::store::KeyRing>(*store_);
  }

  // 파기된(없는) DEK 는 nullptr — 검증기가 key_missing 으로 판정한다.
  std::shared_ptr<const nvr::store::DataKey> resolve(uint64_t key_id) {
    if (auto it = cache_.find(key_id); it != cache_.end()) return it->second;
    std::shared_ptr<nvr::store::DataKey> k;
    if (auto dk = ring_->byId(static_cast<int64_t>(key_id))) {
      k = std::make_shared<nvr::store::DataKey>();
      k->key_id = key_id;
      k->suite = static_cast<kc_suite>(dk->suite);
      k->day = static_cast<uint32_t>(std::stoul(dk->day));
      k->dek = std::move(dk->dek);
      cameras_[key_id] = dk->camera_id;
    }
    return cache_[key_id] = k;
  }
  nvr::store::KeyResolver resolver() {
    return [this](uint64_t id) { return resolve(id); };
  }
  // dek 행의 camera_id(resolve 한 뒤에만)
  std::optional<std::string> cameraOf(uint64_t key_id) const {
    if (auto it = cameras_.find(key_id); it != cameras_.end()) return it->second;
    return std::nullopt;
  }

 private:
  std::unique_ptr<nvr::store::IKwkProvider> provider_;  // store_ 보다 오래 산다(먼저 선언)
  std::unique_ptr<nvr::store::KeyStore> store_;
  std::unique_ptr<nvr::store::KeyRing> ring_;
  std::map<uint64_t, std::shared_ptr<const nvr::store::DataKey>> cache_;
  std::map<uint64_t, std::string> cameras_;
};

// 감사 DB 의 rec.file_close(앵커) · rec.recover(복구 기록) 행. 키는 (camera, file_id).
// detail 은 {file_id, camera, key_id, last_seq, file_end_tag(16진 32자)} 이다.
struct AuditRows {
  std::map<std::pair<std::string, uint64_t>, nvr::store::FileAnchor> anchors;
  std::map<std::pair<std::string, uint64_t>, nlohmann::json> recovers;

  static AuditRows load(const fs::path& path) {
    AuditRows a;
    if (path.empty()) return a;
    Db db(path);
    for (const auto& r : db.query("SELECT action, detail, ts_us FROM audit "
                                  "WHERE action IN ('rec.file_close','rec.recover') ORDER BY id")) {
      const auto d = nlohmann::json::parse(r[1], nullptr, false);
      if (!d.is_object() || !d.contains("camera") || !d["camera"].is_string() || !d.contains("file_id") ||
          !d["file_id"].is_number_unsigned())
        continue;
      const auto key = std::make_pair(d["camera"].get<std::string>(), d["file_id"].get<uint64_t>());
      if (r[0] == "rec.recover") {
        a.recovers[key].push_back({{"ts_us", std::stoll(r[2].empty() ? "0" : r[2])}, {"detail", d}});
        continue;
      }
      nvr::store::FileAnchor fa;
      fa.last_seq = d.value("last_seq", 0u);
      const auto tag = nvr::hexDecode(d.value("file_end_tag", std::string()));
      if (tag && tag->size() == fa.file_end_tag.size()) std::copy(tag->begin(), tag->end(), fa.file_end_tag.begin());
      a.anchors[key] = fa;  // 같은 파일이면 마지막 행
    }
    return a;
  }
};

struct FileResult {
  fs::path path;
  std::optional<nvr::store::FileHeaderInfo> header;
  nvr::store::VerifyReport verify;
  bool anchored = false;
  nlohmann::json recovers = nlohmann::json::array();
};

// 판정이 나쁜 순서. 보고의 integrity.verdict 는 가장 나쁜 파일의 판정이다.
int severity(Verdict v) {
  switch (v) {
    case Verdict::Ok: return 0;
    case Verdict::OkOpen: return 1;
    case Verdict::Recovered: return 2;
    case Verdict::Incomplete: return 3;
    case Verdict::Tampered: return 4;
    case Verdict::KeyMissing: return 5;
  }
  return 4;
}

int exitCodeOf(Verdict v) {
  if (v == Verdict::KeyMissing) return kExitFail;
  return severity(v) >= severity(Verdict::Incomplete) ? kExitIntegrity : kExitOk;
}

// 입력을 (파일 시작 시각, file_id) 순서로 놓는다. 헤더를 읽을 수 없는 파일은 뒤로(검증기가 판정한다).
std::vector<FileResult> orderInputs(const std::vector<fs::path>& inputs) {
  std::vector<FileResult> files;
  for (const auto& p : inputs) files.push_back({p, BlockReader::peekHeader(p), {}, false, nlohmann::json::array()});
  auto key = [](const FileResult& f) {
    return f.header ? std::make_tuple(0, f.header->created_us, f.header->file_id)
                    : std::make_tuple(1, int64_t{0}, uint64_t{0});
  };
  std::stable_sort(files.begin(), files.end(), [&](const auto& a, const auto& b) { return key(a) < key(b); });
  return files;
}

void verifyOne(FileResult& f, Keys& keys, const AuditRows& audit) {
  const nvr::store::FileAnchor* anchor = nullptr;
  if (f.header) {
    const auto k = std::make_pair(f.header->camera.str(), f.header->file_id);
    if (auto it = audit.anchors.find(k); it != audit.anchors.end()) anchor = &it->second;
    if (auto it = audit.recovers.find(k); it != audit.recovers.end()) f.recovers = it->second;
  }
  f.anchored = anchor != nullptr;
  f.verify = nvr::store::verifyFile(f.path, keys.resolver(), anchor);
  // 검증기는 dek 행의 suite · day 만 대조한다 — 다른 카메라의 같은 날 DEK 로 쓴 파일을 끼워 넣은 것은 여기서 잡는다.
  if (f.header && f.verify.header_ok) {
    const auto cam = keys.cameraOf(f.header->key_id);
    if (cam && *cam != f.header->camera.str()) {
      f.verify.verdict = Verdict::Tampered;
      f.verify.issues.push_back("헤더의 camera 가 DEK 행(" + *cam + ")과 다르다");
    }
  }
}

// 인증된 레코드만 seq 순서로 읽어 범위 안의 영상 FRAME 을 frames 에 더한다. 인증 실패 · Downgrade 레코드는 건너뛴다.
void readFrames(const FileResult& f, Keys& keys, const Options& o, std::vector<ExportFrame>& frames) {
  if (!f.verify.header_ok || f.verify.verdict == Verdict::KeyMissing) return;  // 헤더 태그가 틀린 파일은 열지 않는다
  auto reader = BlockReader::open(f.path, keys.resolver());
  nvr::store::Record rec;
  for (;;) {
    const ReadStatus st = reader->nextRecord(rec);
    if (st == ReadStatus::AuthFailed || st == ReadStatus::Downgrade) continue;
    if (st != ReadStatus::Ok) break;  // End · Eof · Truncated · BadHeader · BadTail(FILE_END)
    if (rec.type != nvr::store::RecordType::Frame || rec.track != nvr::Track::Video) continue;
    if (rec.codec != nvr::Codec::H264 && rec.codec != nvr::Codec::H265) continue;
    if (rec.ts_us < o.from_us || rec.ts_us >= o.to_us) continue;
    frames.push_back({rec.ts_us, 0, (rec.flags & nvr::store::kFlagKey) != 0,
                      (rec.flags & nvr::store::kFlagDiscontinuity) != 0, rec.codec, std::move(rec.payload)});
  }
}

std::string fileSha256(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (!in.good() && !in.eof()) throw std::runtime_error("결과 파일을 읽을 수 없다: " + toUtf8(p));
  uint8_t digest[32];
  if (kc_sha256(bytes.data(), bytes.size(), digest) != KC_OK)
    throw std::runtime_error(std::string("kc_sha256 실패: ") + kc_last_error());
  return nvr::hexEncode(digest);
}

// 보고 경로가 비면 표준 출력에 쓴다(verify).
void writeReport(const fs::path& path, const nlohmann::json& j) {
  if (path.empty()) {
    std::fputs((j.dump(2) + "\n").c_str(), stdout);
    return;
  }
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << j.dump(2) << '\n';
  if (!out) std::fprintf(stderr, "nvr-export: 보고 파일을 쓸 수 없다: %s\n", toUtf8(path).c_str());
}

// files[] · integrity 를 report 에 싣고 가장 나쁜 판정을 돌려준다. 경고는 표준 오류에도 쓴다.
Verdict reportIntegrity(const std::vector<FileResult>& files, nlohmann::json& report) {
  Verdict worst = Verdict::Ok;
  nlohmann::json jfiles = nlohmann::json::array(), warnings = nlohmann::json::array();
  for (const auto& f : files) {
    const auto& v = f.verify;
    if (severity(v.verdict) > severity(worst)) worst = v.verdict;
    nlohmann::json jf{{"path", toUtf8(f.path)},
                      {"verdict", nvr::store::verdictName(v.verdict)},
                      {"issues", v.issues},
                      {"records", v.records},
                      {"auth_failed", v.auth_failed},
                      {"downgrade", v.downgrade},
                      {"seq_gaps", v.seq_gaps},
                      {"pairing_errors", v.pairing_errors},
                      {"header_ok", v.header_ok},
                      {"file_end_ok", v.file_end_ok},
                      {"anchor", f.anchored}};
    if (f.header) {
      jf["camera_id"] = f.header->camera.str();
      jf["file_id"] = f.header->file_id;
      jf["key_id"] = f.header->key_id;
      jf["cipher_suite"] = f.header->cipher_suite;
      jf["created_us"] = f.header->created_us;
    }
    std::string warning;
    if (v.verdict == Verdict::Recovered) {
      warning = toUtf8(f.path) + ": 전원 차단 복구 — 끝부분 손실 가능";
      jf["audit"] = f.recovers;  // 감사 rec.recover 행(--audit-db 가 있을 때)
    } else if (v.verdict == Verdict::OkOpen) {
      warning = toUtf8(f.path) + ": 녹화 중 파일";
    }
    if (!warning.empty()) {
      warnings.push_back(warning);
      std::fprintf(stderr, "nvr-export: 경고 — %s\n", warning.c_str());
    }
    if (exitCodeOf(v.verdict) != kExitOk)
      std::fprintf(stderr, "nvr-export: %s — %s\n", toUtf8(f.path).c_str(), nvr::store::verdictName(v.verdict));
    jfiles.push_back(std::move(jf));
  }
  report["files"] = std::move(jfiles);
  report["integrity"] = {{"verdict", nvr::store::verdictName(worst)}, {"warnings", std::move(warnings)}};
  return worst;
}

int runMuxStdio(const std::vector<std::string>& args) {
  fs::path out_dir = ".";
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i] == "--mux-stdio") continue;
    if (args[i] == "--out-dir" && i + 1 < args.size()) {
      out_dir = fromUtf8(args[++i]);
      continue;
    }
    std::fprintf(stderr, "nvr-export: --mux-stdio 와 함께 쓸 수 없는 인자: %s\n%s", args[i].c_str(), kUsage);
    return kExitFail;
  }
#ifdef _WIN32
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);  // file_done 줄은 LF 로 끝난다(CRLF 로 바뀌지 않게)
#endif
  namespace nvmx = nvr::exports::nvmx;
  std::vector<fs::path> made;
  try {
    nvmx::Reader reader([](uint8_t* buf, size_t n) { return std::fread(buf, 1, n, stdin); });
    std::unique_ptr<nvr::exports::Mp4Muxer> mux;  // 끝내지 못하고 나가면 소멸자가 반쯤 쓴 파일을 지운다
    nvmx::BeginFile cur;
    for (;;) {
      nvmx::Message m = reader.next();
      switch (m.type) {
        case nvmx::MsgType::BeginFile: {
          cur = std::move(m.begin);  // 이름은 Reader 가 safeFileName 으로 확인했다
          nvr::exports::Mp4Options opt;
          opt.codec = cur.codec;
          opt.creation_time_us = cur.creation_time_us;
          opt.subtitles = cur.subtitles;
          if (cur.watermark == "subtitle") opt.watermark_text = cur.watermark_text;
          opt.tz_offset_min = cur.tz_offset_min;
          made.push_back(out_dir / fromUtf8(cur.name));
          mux = std::make_unique<nvr::exports::Mp4Muxer>(made.back(), opt);
          break;
        }
        case nvmx::MsgType::Frame: mux->add(m.frame); break;
        case nvmx::MsgType::EndFile:
          mux->finish();
          mux.reset();
          std::printf("file_done %s\n", nlohmann::json{{"n", cur.n}, {"name", cur.name}}.dump().c_str());
          std::fflush(stdout);
          break;
        case nvmx::MsgType::End: return kExitOk;
      }
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "nvr-export: %s\n", e.what());
    std::error_code ec;
    for (const auto& p : made) fs::remove(p, ec);
    return kExitFail;
  }
}

int run(const std::vector<std::string>& args) {
  if (std::find(args.begin(), args.end(), "--mux-stdio") != args.end()) return runMuxStdio(args);
  Options o;
  try {
    o = parseArgs(args);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "nvr-export: %s\n%s", e.what(), kUsage);
    return kExitFail;
  }

  nlohmann::json report{{"ok", false}};
  if (!o.verify_only) report["output"] = toUtf8(o.output);
  bool output_started = false;
  try {
    if (kc_init() != KC_OK) throw std::runtime_error(std::string("kc_init 실패: ") + kc_last_error());

    Keys keys(o);
    const AuditRows audit = AuditRows::load(o.audit_db);
    std::vector<FileResult> files = orderInputs(o.inputs);
    for (auto& f : files) verifyOne(f, keys, audit);
    const Verdict worst = reportIntegrity(files, report);
    const int verdict_exit = exitCodeOf(worst);
    if (o.verify_only) {
      report["ok"] = verdict_exit == kExitOk;
      writeReport(o.report, report);
      return verdict_exit;
    }
    if (worst == Verdict::KeyMissing) throw std::runtime_error("DEK 가 없는(파기된) 파일이 있어 내보낼 수 없다");

    std::vector<ExportFrame> frames;
    for (const auto& f : files) readFrames(f, keys, o, frames);

    if (std::none_of(frames.begin(), frames.end(), [](const ExportFrame& f) { return f.key; }))
      throw std::runtime_error("범위 안에 키프레임이 없어 내보낼 것이 없다");

    // 리먹스는 nvrexport_mux(--mux-stdio 와 같은 먹서): 첫 키프레임부터, 그 코덱만, B 프레임 · 파라미터셋 없음은 거부
    output_started = true;
    nvr::exports::Mp4Muxer mux(o.output);
    for (const auto& f : frames) mux.add(f);
    const nvr::exports::Mp4Result r = mux.finish();

    report["ok"] = verdict_exit == kExitOk;
    report["output_sha256"] = fileSha256(o.output);
    report["codec"] = nvr::codecName(r.codec);
    report["width"] = r.width;
    report["height"] = r.height;
    report["frames"] = r.frames;
    report["keyframes"] = r.keyframes;
    report["start_us"] = r.start_us;
    report["end_us"] = r.end_us;
    writeReport(o.report, report);
    return verdict_exit;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "nvr-export: %s\n", e.what());
    // 반쯤 쓴 mp4 를 남기지 않는다.
    std::error_code ec;
    if (output_started) fs::remove(o.output, ec);
    report["ok"] = false;
    report["error"] = e.what();
    writeReport(o.report, report);
    return kExitFail;
  }
}

}  // namespace

#ifdef _WIN32
// 한글 경로를 잃지 않게 넓은 문자 인자를 UTF-8 로 바꾼다.
int wmain(int argc, wchar_t** argv) {
  std::vector<std::string> args;
  for (int i = 1; i < argc; ++i) args.push_back(toUtf8(fs::path(argv[i])));
  return run(args);
}
#else
int main(int argc, char** argv) { return run({argv + 1, argv + argc}); }
#endif
