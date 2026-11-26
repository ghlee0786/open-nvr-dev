// nvr-export — .nvb 블록 파일을 검증 · 복호화해 MP4 로 리먹스(재인코딩 없음)하거나 암호화 반출 패키지(nvb_player)로
// 다시 쓰고 무결성 보고 JSON 을 쓴다.
//
//   nvr-export [--data-dir <dir> | --instance <이름>] [--config <nvr-server.json>] [--audit-db <db>] [--from <us>] [--to <us>]
//              [--format mp4] --reason <사유> -o <out.mp4> [--report <json>] <in.nvb>...
//   nvr-export [...같은 앞부분] --format nvb_player --password-stdin [--reason <사유>] -o <폴더> [--report <json>] <in.nvb>...
//   nvr-export verify [--data-dir <dir> | --instance <이름>] [--audit-db <db>] [--report <json>] <in.nvb>...
//   nvr-export verify-package <패키지 폴더> --password-stdin [--report <json>]
//
// 반출 형식(PRD R16 · 34장 1.3.1 ④): 서버 설정(nvr-server.json)의 product.profile 이 certified 면 평문 MP4 반출을
// format_not_allowed(종료 코드 4)로 거부한다. standard 는 --reason 을 받아야 MP4 를 쓰고 경고를 남긴다. 설정 파일은
// --config > <data-dir>/nvr-server.json > (데이터 폴더를 주지 않았으면) 판의 기본 설정 파일 순서로 찾고, 없으면 standard 다.
// nvb_player 는 <폴더>/<export_id>/ 에 반출 패키지(package.h)를 만든다. 반출 비밀번호는 표준 입력 한 줄로만 받는다
// (명령줄 · 환경 변수 없음, R8.5 규칙). 보고 기본 경로는 <폴더>/<export_id>.report.json 이다. verify-package 는 키 저장소
// 없이 비밀번호만으로 패키지를 검증한다(종료 코드 0 = 정상, 3 = 변조, 1 = 비밀번호 · 형식 오류).
// 반출 감사 export.complete 는 보고 JSON 의 audit 에만 싣는다 — --audit-db 는 읽기 전용 앵커이고, 서버 감사 체인(HMAC)에
// 행을 잇는 것은 감사 키를 가진 서버만 한다.
//
// --data-dir 를 주지 않으면 판(nvr::Edition)의 서버 데이터 폴더를 쓴다(--instance 는 개발 판만). 다른 판의 데이터 폴더는 거부한다.
// 키는 <dir>/keys/keys.db 를 그 노드의 KWK 공급자(keys.db 의 활성 KEK 에 적힌 공급자 — Windows DPAPI 머신 범위 ·
// Linux systemd-creds)로 KeyStore::open 해서만 얻는다. 패스프레이즈를 명령줄 · 환경 변수로 받지 않는다.
// NVR_INSECURE_DEV 빌드만 test-passphrase 공급자의 패스프레이즈를 --test-passphrase-stdin 으로 표준 입력에서 받는다.
// --audit-db 는 감사 행 rec.file_close(닫힌 파일의 last_seq · FILE_END 태그)를 파일 밖 앵커로 쓴다.
// 파일은 (파일 시작 시각, file_id) 순서로, 파일 안은 seq 순서로 잇는다. 범위는 UTC 마이크로초 [from, to) 이고,
// 내보내기는 범위 안 첫 키프레임부터 시작한다. 보고 JSON 기본 경로는 <out>.report.json(verify 는 표준 출력)이다.
// 종료 코드(검증 판정): 0 = ok · ok_open · recovered(복구 파일은 경고), 3 = incomplete · tampered(내보낼 수 있는 레코드는
//   내보낸다), 1 = key_missing 또는 실패(인자 · 키 · 입출력 · 내보낼 프레임 없음 · B 프레임 · 약한 비밀번호),
//   4 = format_not_allowed(인증 구성의 MP4).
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
#include <set>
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
#include "nvrcore/nal.h"
#include "nvrstore/block.h"
#include "nvrstore/keys.h"
#include "nvrstore/verify.h"
#include "package.h"

// FFmpeg 헤더는 /W4 에서 경고를 내므로 그 범위만 끈다.
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace fs = std::filesystem;
using nvr::store::BlockReader;
using nvr::store::ReadStatus;
using nvr::store::Verdict;

namespace {

constexpr int kExitOk = 0, kExitFail = 1, kExitIntegrity = 3, kExitNotAllowed = 4;
constexpr AVRational kTimeBase{1, 90000};

std::string toUtf8(const fs::path& p) {
  const auto u = p.u8string();
  return {u.begin(), u.end()};
}
fs::path fromUtf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

// 서버 설정 파일(nvr-server.json). 읽을 수 없거나 JSON 객체가 아니면 실패한다 — 인증 구성을 일반 구성으로 잘못 보지 않게.
nlohmann::json readConfig(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw std::invalid_argument("설정 파일을 열 수 없다: " + toUtf8(p));
  auto j = nlohmann::json::parse(in, nullptr, false);
  if (!j.is_object()) throw std::invalid_argument("설정 파일이 JSON 객체가 아니다: " + toUtf8(p));
  return j;
}

struct Options {
  bool verify_only = false;
  bool verify_package = false;
  bool test_passphrase_stdin = false;
  bool password_stdin = false;
  bool data_dir_given = false;  // --data-dir · --instance · --config 의 data_dir 로 정했는지
  fs::path data_dir, audit_db, output, report, config;
  std::string instance, format = "mp4", reason;
  int64_t from_us = std::numeric_limits<int64_t>::min();
  int64_t to_us = std::numeric_limits<int64_t>::max();
  std::vector<fs::path> inputs;
};

// 키 저장소의 패스프레이즈 · 키 파일 옵션은 없다(--test-passphrase-stdin 은 개발 빌드 전용이라 싣지 않는다).
// 반출 비밀번호는 표준 입력(--password-stdin)으로만 받는다.
const char* const kUsage =
    "사용법: nvr-export [--data-dir <dir> | --instance <이름>] [--config <nvr-server.json>] [--audit-db <db>]\n"
    "                  [--from <us>] [--to <us>] [--format mp4] --reason <사유> -o <out.mp4> [--report <json>] <in.nvb>...\n"
    "        nvr-export [...] --format nvb_player --password-stdin [--reason <사유>] -o <폴더> [--report <json>] <in.nvb>...\n"
    "        nvr-export verify [--data-dir <dir> | --instance <이름>] [--audit-db <db>] [--report <json>] <in.nvb>...\n"
    "        nvr-export verify-package <패키지 폴더> --password-stdin [--report <json>]\n";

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
  } else if (!args.empty() && args[0] == "verify-package") {
    // 받는 쪽 PC 에서 돈다 — 키 저장소 · 데이터 폴더를 쓰지 않는다.
    o.verify_package = true;
    for (i = 1; i < args.size(); ++i) {
      const std::string& a = args[i];
      if (a == "--password-stdin") o.password_stdin = true;
      else if (a == "--report" && i + 1 < args.size()) o.report = fromUtf8(args[++i]);
      else if (a.size() > 1 && a[0] == '-') throw std::invalid_argument("모르는 옵션: " + a);
      else if (o.output.empty()) o.output = fromUtf8(a);
      else throw std::invalid_argument("패키지 폴더는 하나다");
    }
    if (o.output.empty()) throw std::invalid_argument("패키지 폴더가 없다");
    if (!o.password_stdin) throw std::invalid_argument("--password-stdin 이 없다(반출 비밀번호는 표준 입력으로 받는다)");
    return o;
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
    else if (!o.verify_only && a == "--format") o.format = value();
    else if (!o.verify_only && a == "--reason") o.reason = value();
    else if (!o.verify_only && a == "--password-stdin") o.password_stdin = true;
    else if (!o.verify_only && a == "--config") o.config = fromUtf8(value());
#ifdef NVR_INSECURE_DEV
    else if (a == "--test-passphrase-stdin") o.test_passphrase_stdin = true;
#endif
    else if (a.size() > 1 && a[0] == '-') throw std::invalid_argument("모르는 옵션: " + a);
    else o.inputs.push_back(fromUtf8(a));
  }
  // 키는 그 노드의 keys.db 에서만 연다 — 데이터 폴더를 주지 않으면 이 판의 서버 데이터 폴더다.
  const nvr::Edition& ed = nvr::Edition::current();
  o.data_dir_given = !o.data_dir.empty() || !o.instance.empty();
  if (!o.instance.empty()) {
    if (auto why = ed.rejectInstance(o.instance)) throw std::invalid_argument(*why);
    if (!o.data_dir.empty()) throw std::invalid_argument("--data-dir 와 --instance 는 함께 쓰지 않는다");
    o.data_dir = ed.defaultDataDir(o.instance);
  }
  // --config 만 주면 서버처럼 그 설정의 data_dir 를 쓴다.
  if (o.data_dir.empty() && !o.config.empty()) {
    o.data_dir = fromUtf8(readConfig(o.config).value("data_dir", std::string()));
    o.data_dir_given = !o.data_dir.empty();
  }
  if (o.data_dir.empty()) o.data_dir = ed.defaultDataDir();
  if (auto why = ed.rejectDataDir(o.data_dir)) throw std::invalid_argument(*why);
  if (o.inputs.empty()) throw std::invalid_argument("입력 .nvb 파일이 없다");
  if (!o.verify_only) {
    if (o.output.empty()) throw std::invalid_argument("출력(-o)이 없다");
    if (o.from_us >= o.to_us) throw std::invalid_argument("--from 은 --to 보다 앞이어야 한다");
    if (o.format != "mp4" && o.format != "nvb_player") throw std::invalid_argument("--format 은 mp4 · nvb_player 다: " + o.format);
    if (o.format == "nvb_player" && !o.password_stdin)
      throw std::invalid_argument("nvb_player 는 --password-stdin 으로 반출 비밀번호를 받는다");
    if (o.format == "mp4" && o.password_stdin) throw std::invalid_argument("--password-stdin 은 nvb_player 에만 쓴다");
    // 패키지 보고의 기본 경로는 export_id 가 정해진 뒤에 고른다.
    if (o.report.empty() && o.format == "mp4") o.report = fs::path(o.output).concat(".report.json");
  }
  return o;
}

// 서버 설정의 product.profile(standard · certified, PRD R21.8). 설정 파일을 찾는 순서는 머리 주석.
std::string serverProfile(const Options& o) {
  fs::path cfg = o.config;
  if (cfg.empty() && fs::is_regular_file(o.data_dir / "nvr-server.json")) cfg = o.data_dir / "nvr-server.json";
  if (cfg.empty() && !o.data_dir_given) {
    const fs::path def = nvr::Edition::current().defaultConfigPath();
    if (!def.empty() && fs::is_regular_file(def)) cfg = def;
  }
  if (cfg.empty()) return "standard";  // 서버도 설정 파일이 없으면 standard 다
  const auto j = readConfig(cfg);
  std::string profile = "standard";
  if (auto p = j.find("product"); p != j.end() && p->is_object()) {
    const auto v = p->find("profile");
    if (v != p->end()) {
      if (!v->is_string()) throw std::runtime_error("product.profile 은 문자열이어야 한다: " + toUtf8(cfg));
      profile = v->get<std::string>();
    }
  }
  if (profile != "standard" && profile != "certified")
    throw std::runtime_error("product.profile 은 standard|certified 중 하나여야 한다: " + toUtf8(cfg));
  return profile;
}

// 표준 입력 한 줄(끝의 CR 제거). 반출 비밀번호는 여기로만 받는다.
std::string readPasswordLine() {
  std::string pw;
  std::getline(std::cin, pw);
  if (!pw.empty() && pw.back() == '\r') pw.pop_back();
  if (pw.empty()) throw std::runtime_error("표준 입력에 반출 비밀번호가 없다");
  return pw;
}

// 다 쓴 비밀번호를 지운다.
struct PasswordWipe {
  std::string& s;
  ~PasswordWipe() {
    if (!s.empty()) kc_secure_zero(s.data(), s.size());
    s.clear();
  }
};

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

struct VideoFrame {
  int64_t ts_us = 0;
  bool key = false, discontinuity = false;
  nvr::Codec codec = nvr::Codec::Unknown;
  std::vector<uint8_t> data;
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
void readFrames(const FileResult& f, Keys& keys, const Options& o, std::vector<VideoFrame>& frames) {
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
    frames.push_back({rec.ts_us, (rec.flags & nvr::store::kFlagKey) != 0,
                      (rec.flags & nvr::store::kFlagDiscontinuity) != 0, rec.codec, std::move(rec.payload)});
  }
}

std::string avError(int rc) {
  char buf[AV_ERROR_MAX_STRING_SIZE] = {};
  av_strerror(rc, buf, sizeof buf);
  return buf;
}

void check(int rc, const char* what) {
  if (rc < 0) throw std::runtime_error(std::string("FFmpeg ") + what + " 실패: " + avError(rc));
}

// pts = dts 로 리먹스하므로 표시 순서가 디코딩 순서와 다른(재정렬하는) B 프레임은 담을 수 없다. FFmpeg 파서로 그림 순서
// 번호(POC)만 읽어(디코딩 없음) 키프레임 뒤에서 POC 가 앞 그림보다 작아지면 B 프레임으로 본다. 슬라이스 종류로 보지 않는 것은
// H.265 인코더가 재정렬 없는 P 그림도 B 슬라이스(low-delay B)로 내기 때문이다.
bool hasBFrames(nvr::Codec codec, const std::vector<VideoFrame>& frames) {
  AVCodecParserContext* parser = av_parser_init(codec == nvr::Codec::H265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264);
  AVCodecContext* ctx = avcodec_alloc_context3(nullptr);
  if (parser == nullptr || ctx == nullptr) {
    av_parser_close(parser);
    avcodec_free_context(&ctx);
    throw std::runtime_error("FFmpeg 파서를 만들 수 없다");
  }
  parser->flags |= PARSER_FLAG_COMPLETE_FRAMES;  // 레코드 하나가 액세스 유닛 하나다
  bool found = false;
  int max_poc = 0;
  std::vector<uint8_t> buf;
  for (const auto& f : frames) {
    buf.assign(f.data.begin(), f.data.end());
    buf.resize(f.data.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);  // 파서는 끝 너머 채움을 읽는다
    uint8_t* out = nullptr;
    int out_size = 0;
    av_parser_parse2(parser, ctx, &out, &out_size, buf.data(), static_cast<int>(f.data.size()), AV_NOPTS_VALUE,
                     AV_NOPTS_VALUE, 0);
    const int poc = parser->output_picture_number;
    if (!f.key && poc < max_poc) {
      found = true;
      break;
    }
    max_poc = f.key ? poc : std::max(max_poc, poc);  // IDR 은 POC 를 0 으로 되돌린다
  }
  av_parser_close(parser);
  avcodec_free_context(&ctx);
  return found;
}

// mp4 muxer 는 Annex-B extradata 를 보고 avcC/hvcC 를 만들고 패킷을 길이 접두 형식으로 바꾼다 — 재인코딩은 없다.
void writeMp4(const fs::path& out, nvr::Codec codec, std::pair<int, int> size, const std::vector<uint8_t>& extradata,
              const std::vector<VideoFrame>& frames) {
  const std::string out_utf8 = toUtf8(out);  // FFmpeg 는 Windows 에서도 경로를 UTF-8 로 받는다.
  AVFormatContext* raw = nullptr;
  check(avformat_alloc_output_context2(&raw, nullptr, "mp4", out_utf8.c_str()), "mp4 출력 준비");
  auto close = [](AVFormatContext* oc) {
    if (oc->pb != nullptr) avio_closep(&oc->pb);
    avformat_free_context(oc);
  };
  std::unique_ptr<AVFormatContext, decltype(close)> oc(raw, close);

  AVStream* st = avformat_new_stream(oc.get(), nullptr);
  if (st == nullptr) throw std::runtime_error("FFmpeg 스트림을 만들 수 없다");
  st->time_base = kTimeBase;
  AVCodecParameters* par = st->codecpar;
  par->codec_type = AVMEDIA_TYPE_VIDEO;
  par->codec_id = codec == nvr::Codec::H265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
  par->width = size.first;
  par->height = size.second;
  par->extradata = static_cast<uint8_t*>(av_mallocz(extradata.size() + AV_INPUT_BUFFER_PADDING_SIZE));
  if (par->extradata == nullptr) throw std::bad_alloc();
  std::memcpy(par->extradata, extradata.data(), extradata.size());
  par->extradata_size = static_cast<int>(extradata.size());

  check(avio_open(&oc->pb, out_utf8.c_str(), AVIO_FLAG_WRITE), "출력 파일 열기");
  check(avformat_write_header(oc.get(), nullptr), "mp4 헤더 쓰기");

  // B 프레임은 거부했으므로 pts = dts 이다. 시각은 기준 프레임으로부터의 경과이고, DISCONTINUITY(카메라 재시작 · 시계
  // 점프)에서는 앞 프레임 바로 뒤를 새 기준으로 잡는다. mp4 는 dts 가 늘어나야 하므로 같거나 앞선 시각이면 1 tick 민다.
  std::vector<int64_t> pts(frames.size());
  int64_t base_ts = frames.front().ts_us, base_pts = 0, step = kTimeBase.den / 30;
  for (size_t i = 0; i < frames.size(); ++i) {
    if (i > 0 && frames[i].discontinuity) {
      base_ts = frames[i].ts_us;
      base_pts = pts[i - 1] + step;
    }
    pts[i] = base_pts + av_rescale(frames[i].ts_us - base_ts, kTimeBase.den, 1'000'000);
    if (i > 0 && pts[i] <= pts[i - 1]) pts[i] = pts[i - 1] + 1;
    if (i > 0 && !frames[i].discontinuity) step = pts[i] - pts[i - 1];
  }
  auto pkt_free = [](AVPacket* p) { av_packet_free(&p); };
  std::unique_ptr<AVPacket, decltype(pkt_free)> pkt(av_packet_alloc(), pkt_free);
  if (!pkt) throw std::bad_alloc();
  int64_t last_duration = kTimeBase.den / 30;
  for (size_t i = 0; i < frames.size(); ++i) {
    const auto& f = frames[i];
    check(av_new_packet(pkt.get(), static_cast<int>(f.data.size())), "패킷 할당");
    std::memcpy(pkt->data, f.data.data(), f.data.size());
    pkt->stream_index = st->index;
    pkt->pts = pkt->dts = pts[i];
    if (i + 1 < frames.size()) last_duration = pts[i + 1] - pts[i];
    pkt->duration = last_duration;
    if (f.key) pkt->flags |= AV_PKT_FLAG_KEY;
    av_packet_rescale_ts(pkt.get(), kTimeBase, st->time_base);
    const int rc = av_write_frame(oc.get(), pkt.get());
    av_packet_unref(pkt.get());
    check(rc, "패킷 쓰기");
  }
  check(av_write_trailer(oc.get()), "mp4 끝맺기");
  check(avio_closep(&oc->pb), "출력 파일 닫기");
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

// 반출 감사 행 export.complete(PRD R8.11)의 내용. 이 도구는 감사 체인에 쓰지 않으므로 보고에만 싣는다(머리 주석).
nlohmann::json auditComplete(const Options& o, const std::vector<FileResult>& files, int64_t from_us, int64_t to_us,
                             nlohmann::json out_files, const std::string& export_id = {}) {
  std::set<std::string> cameras;
  for (const auto& f : files)
    if (f.header) cameras.insert(f.header->camera.str());
  nlohmann::json detail{{"format", o.format},
                        {"cameras", std::vector<std::string>(cameras.begin(), cameras.end())},
                        {"from_us", from_us},
                        {"to_us", to_us},
                        {"files", std::move(out_files)}};
  if (!export_id.empty()) detail["export_id"] = export_id;
  if (!o.reason.empty()) detail["reason"] = o.reason;
  return {{"action", "export.complete"},
          {"detail", std::move(detail)},
          {"recorded", false},
          {"note", "감사 DB 는 읽기 전용 앵커다 — 감사 체인 행은 서버가 남긴다"}};
}

int runVerifyPackage(const Options& o) {
  nlohmann::json report{{"ok", false}, {"package", toUtf8(o.output)}};
  std::string pw;
  try {
    PasswordWipe wipe{pw};
    if (kc_init() != KC_OK) throw std::runtime_error(std::string("kc_init 실패: ") + kc_last_error());
    pw = readPasswordLine();
    auto r = nvr::exporter::verifyPackage(o.output, pw);
    r["package"] = toUtf8(o.output);
    const bool ok = r.value("ok", false);
    if (!ok) std::fprintf(stderr, "nvr-export: 패키지 검증 실패 — tampered\n");
    writeReport(o.report, r);
    return ok ? kExitOk : kExitIntegrity;
  } catch (const nvr::exporter::PackageError& e) {
    std::fprintf(stderr, "nvr-export: %s — %s\n", e.code.c_str(), e.what());
    report["error"] = e.code;
    report["message"] = e.what();
    writeReport(o.report, report);
    return e.code == "tampered" ? kExitIntegrity : kExitFail;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "nvr-export: %s\n", e.what());
    report["error"] = e.what();
    writeReport(o.report, report);
    return kExitFail;
  }
}

int run(const std::vector<std::string>& args) {
  Options o;
  try {
    o = parseArgs(args);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "nvr-export: %s\n%s", e.what(), kUsage);
    return kExitFail;
  }
  if (o.verify_package) return runVerifyPackage(o);

  nlohmann::json report{{"ok", false}};
  if (!o.verify_only) report["output"] = toUtf8(o.output);
  bool output_started = false;
  try {
    if (kc_init() != KC_OK) throw std::runtime_error(std::string("kc_init 실패: ") + kc_last_error());

    // 반출 형식 정책: 인증 구성은 평문 MP4 를 내보내지 않는다. 일반 구성은 사유를 받고 경고한다.
    if (!o.verify_only && o.format == "mp4") {
      if (serverProfile(o) == "certified") {
        std::fprintf(stderr, "nvr-export: format_not_allowed — 인증 구성(product.profile=certified)은 평문 MP4 반출을 "
                             "허용하지 않는다. --format nvb_player 를 쓴다\n");
        report["error"] = "format_not_allowed";
        writeReport(o.report, report);
        return kExitNotAllowed;
      }
      if (o.reason.empty()) throw std::runtime_error("평문 MP4 반출은 --reason <사유> 가 필요하다");
      const std::string warning = "평문 MP4 반출 — 암호화되지 않은 영상이 밖으로 나간다(사유: " + o.reason + ")";
      std::fprintf(stderr, "nvr-export: 경고 — %s\n", warning.c_str());
      report["format_warning"] = warning;
    }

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

    if (o.format == "nvb_player") {
      std::string pw;
      PasswordWipe wipe{pw};
      pw = readPasswordLine();
      std::vector<nvr::exporter::PackageSource> sources;
      for (const auto& f : files)
        if (f.verify.header_ok) sources.push_back({f.path});  // 헤더 태그가 틀린 파일은 열지 않는다
      nlohmann::json integrity{{"verdict", report["integrity"]["verdict"]}, {"sources", nlohmann::json::array()}};
      for (const auto& f : report["files"])
        integrity["sources"].push_back({{"camera_id", f.value("camera_id", std::string())},
                                        {"file_id", f.value("file_id", uint64_t{0})},
                                        {"verdict", f["verdict"]},
                                        {"issues", f["issues"]}});
      const auto pkg = nvr::exporter::writePackage(o.output, sources, keys.resolver(), o.from_us, o.to_us, pw, integrity);
      if (o.report.empty()) o.report = fs::path(o.output) / fromUtf8(pkg.export_id + ".report.json");
      nlohmann::json out_files = nlohmann::json::array();
      for (const auto& e : pkg.manifest["files"])
        out_files.push_back({{"n", e["n"]}, {"name", e["name"]}, {"camera", e["camera"]}, {"sha256", e["sha256"]}});
      report["ok"] = verdict_exit == kExitOk;
      report["format"] = o.format;
      report["package"] = toUtf8(pkg.dir);
      report["export_id"] = pkg.export_id;
      report["export_sha256"] = fileSha256(pkg.dir / "export.json");
      report["audit"] = auditComplete(o, files, pkg.manifest["from_us"], pkg.manifest["to_us"], out_files, pkg.export_id);
      writeReport(o.report, report);
      return verdict_exit;
    }

    av_log_set_level(AV_LOG_ERROR);
    std::vector<VideoFrame> frames;
    for (const auto& f : files) readFrames(f, keys, o, frames);

    auto first_key = std::find_if(frames.begin(), frames.end(), [](const VideoFrame& f) { return f.key; });
    if (first_key == frames.end()) throw std::runtime_error("범위 안에 키프레임이 없어 내보낼 것이 없다");
    frames.erase(frames.begin(), first_key);
    const nvr::Codec codec = frames.front().codec;
    // 가운데서 코덱이 바뀌면 한 트랙에 담을 수 없으므로 첫 키프레임의 코덱만 남긴다.
    std::erase_if(frames, [codec](const VideoFrame& f) { return f.codec != codec; });
    if (hasBFrames(codec, frames)) throw std::runtime_error("B 프레임이 있다 — 재인코딩 없이 리먹스할 수 없어 거부한다");

    nvr::nal::ParamSets ps;
    nvr::nal::collectParamSets(codec, frames.front().data, ps);
    if (!ps.complete(codec)) throw std::runtime_error("첫 키프레임에 파라미터셋(SPS/PPS/VPS)이 없다");
    const auto size = nvr::nal::spsResolution(codec, ps.sps);
    if (!size) throw std::runtime_error("SPS 에서 해상도를 읽을 수 없다");

    output_started = true;
    writeMp4(o.output, codec, *size, nvr::nal::toAnnexB(ps, codec), frames);

    const auto keyframes = std::count_if(frames.begin(), frames.end(), [](const VideoFrame& f) { return f.key; });
    report["ok"] = verdict_exit == kExitOk;
    report["output_sha256"] = fileSha256(o.output);
    report["codec"] = nvr::codecName(codec);
    report["width"] = size->first;
    report["height"] = size->second;
    report["frames"] = frames.size();
    report["keyframes"] = keyframes;
    report["start_us"] = frames.front().ts_us;
    report["end_us"] = frames.back().ts_us;
    report["format"] = o.format;
    report["audit"] = auditComplete(o, files, frames.front().ts_us, frames.back().ts_us + 1,
                                    nlohmann::json::array({{{"name", toUtf8(o.output.filename())},
                                                            {"sha256", report["output_sha256"]}}}));
    writeReport(o.report, report);
    return verdict_exit;
  } catch (const nvr::exporter::PackageError& e) {
    std::fprintf(stderr, "nvr-export: %s — %s\n", e.code.c_str(), e.what());
    report["ok"] = false;
    report["error"] = e.code;
    report["message"] = e.what();
    writeReport(o.report, report);
    return kExitFail;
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
