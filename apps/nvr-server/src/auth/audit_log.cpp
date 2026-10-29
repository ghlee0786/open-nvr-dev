#include "auth/audit_log.h"

#include <kcrypto/kcrypto.h>
#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <string_view>
#include <variant>

#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"

namespace nvr::server::auth {

using nlohmann::json;

namespace {

constexpr int64_t kDayUs = 86'400'000'000;
constexpr int64_t kDeniedWindowUs = 60'000'000;
constexpr int64_t kPurgeEveryUs = 3'600'000'000;

constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS audit (
  seq INTEGER PRIMARY KEY,
  node_id TEXT NOT NULL, epoch INTEGER NOT NULL, ts_us INTEGER NOT NULL,
  user_id TEXT, username TEXT, ip TEXT, action TEXT NOT NULL, target TEXT, result TEXT NOT NULL, reason TEXT,
  detail TEXT, category TEXT NOT NULL, chain BLOB NOT NULL);
CREATE INDEX IF NOT EXISTS audit_ts ON audit(ts_us);
CREATE TABLE IF NOT EXISTS audit_checkpoints (seq INTEGER PRIMARY KEY, ts_us INTEGER, rows INTEGER, chain_head BLOB, sent_to TEXT);
CREATE TABLE IF NOT EXISTS audit_inspections (id TEXT PRIMARY KEY, inspector TEXT, from_us INTEGER, to_us INTEGER, scope TEXT,
  result TEXT, action TEXT, ts_us INTEGER);
-- 옛 nvr.db audit 표에서 옮겨 적은 곳까지(importLegacy) — 마지막 id 와 그 행의 옛 chain.
CREATE TABLE IF NOT EXISTS audit_import (source TEXT PRIMARY KEY, last_id INTEGER NOT NULL, chain BLOB);
)SQL";

constexpr const char* kCols =
    "seq,node_id,epoch,ts_us,user_id,username,ip,action,target,result,reason,detail,category,chain";

// 카탈로그 표의 분류. 앞에서부터 처음 맞는 것 — 끝이 '.' 이면 접두어, 아니면 같은 코드.
struct CategoryRule {
  std::string_view code, category;
};
constexpr CategoryRule kCategories[] = {
    {"auth.", "auth"},
    {"session.", "auth"},
    {"client.connect", "auth"},
    {"client.disconnect", "auth"},
    {"perm.", "perm"},
    {"user.", "perm"},
    {"role.", "perm"},
    {"mgmt_ip.", "perm"},
    {"policy.change", "perm"},
    {"camera.move", "perm"},
    {"region.move", "perm"},
    {"group.members", "perm"},
    {"live.view", "view"},
    {"playback.view", "view"},
    {"snapshot.view", "view"},
    {"audio.listen", "view"},
    {"access.denied", "view"},
    {"snapshot.save", "export"},
    {"export.", "export"},
    {"request.", "request"},
    {"retention.", "retention"},
    {"bookmark.", "retention"},
    {"rec.", "retention"},
    {"crypto.shred", "retention"},
    {"storage.volume_failed", "retention"},
    {"storage.volume_attach", "retention"},
    {"storage.volume_detach", "retention"},
    {"storage.retention_shortfall", "retention"},
    {"crypto.", "security"},
    {"tls.", "security"},
    {"system.clock_unsynced", "security"},
    {"clock.step", "security"},
    {"system.selftest", "security"},
    {"system.unclean_shutdown", "security"},
    {"integrity.", "security"},
    {"config.reseal", "security"},
    {"config.profile", "security"},
    {"system.doctor", "security"},
    {"system.diagnostics", "security"},
    {"system.upgrade_window", "security"},
    {"audit.capacity", "security"},
    {"audit.full", "security"},
    {"client.update", "security"},
    {"client_update.", "security"},
    {"ptz.", "security"},
    {"unmask", "security"},
    {"audit.", "audit"},
};

// 가득 찬 뒤에도 예약 영역에 쓰는 행 — 로그인 · 라이브 시청 기록 · 보안 기능 이벤트, 그리고 감사자가 내보내기 · 정리로
// 공간을 되찾는 동안의 감사 분류 행. 녹화의 보존 · 용량 파기(rec.delete · crypto.shred)도 — 녹화는 가득 찬 뒤에도 계속하므로
// 그 정리를 기록 없이 하지 않게.
bool reserved(const std::string& action, const std::string& category) {
  return category == "auth" || category == "security" || category == "audit" || action == "live.view" ||
         action == "rec.delete" || action == "crypto.shred";
}

int levelRank(const std::string& level) {
  if (level == "full") return 3;
  if (level == "critical") return 2;
  if (level == "warn") return 1;
  return 0;
}

[[noreturn]] void fail(sqlite3* db, const char* what) {
  throw std::runtime_error(std::string("audit.db: ") + what + " 실패 — " + sqlite3_errmsg(db));
}

void execSql(sqlite3* db, const char* sql) {
  char* err = nullptr;
  if (sqlite3_exec(db, sql, nullptr, nullptr, &err) != SQLITE_OK) {
    std::string msg = std::string("audit.db: SQL 실행 실패 — ") + (err ? err : "?");
    sqlite3_free(err);
    throw std::runtime_error(msg);
  }
}

std::string utf8(const std::filesystem::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

// recindex.cpp · event_index.cpp 의 Stmt 와 같은 모양(이 파일이 쓰는 것만). 공유하는 내부 헤더가 없어 따로 둔다.
class Stmt {
 public:
  Stmt(sqlite3* db, const std::string& sql) : db_(db) {
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &s_, nullptr) != SQLITE_OK) fail(db, "prepare");
  }
  ~Stmt() { sqlite3_finalize(s_); }
  Stmt(const Stmt&) = delete;
  Stmt& operator=(const Stmt&) = delete;

  Stmt& bind(int i, int64_t v) {
    sqlite3_bind_int64(s_, i, v);
    return *this;
  }
  // "" 은 NULL 로 넣는다.
  Stmt& bind(int i, const std::string& v) {
    if (v.empty()) {
      sqlite3_bind_null(s_, i);
    } else {
      bindText(i, v);
    }
    return *this;
  }
  // 빈 문자열도 '' 로 넣는다(NOT NULL 열 · "?=''" 조건).
  Stmt& bindText(int i, const std::string& v) {
    sqlite3_bind_text(s_, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
    return *this;
  }
  Stmt& bind(int i, const std::vector<uint8_t>& v) {
    sqlite3_bind_blob(s_, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
    return *this;
  }
  bool step() {
    const int rc = sqlite3_step(s_);
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    fail(db_, "step");
  }
  void run() { step(); }

  bool isNull(int c) { return sqlite3_column_type(s_, c) == SQLITE_NULL; }
  int64_t i64(int c) { return sqlite3_column_int64(s_, c); }
  std::string text(int c) {
    const auto* p = sqlite3_column_text(s_, c);
    return p ? std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(sqlite3_column_bytes(s_, c))) : "";
  }
  std::vector<uint8_t> blob(int c) {
    const auto* p = static_cast<const uint8_t*>(sqlite3_column_blob(s_, c));
    return p ? std::vector<uint8_t>(p, p + sqlite3_column_bytes(s_, c)) : std::vector<uint8_t>{};
  }

 private:
  sqlite3* db_;
  sqlite3_stmt* s_ = nullptr;
};

int64_t scalar(sqlite3* db, const char* sql) {
  Stmt s(db, sql);
  return s.step() ? s.i64(0) : 0;
}

struct Row {
  int64_t seq = 0, epoch = 0, ts_us = 0;
  std::string node_id, user_id, username, ip, action, target, result, reason, detail, category;
  std::vector<uint8_t> chain;
};

// kCols 순서로 읽는다.
Row readRow(Stmt& s) {
  Row r;
  r.seq = s.i64(0);
  r.node_id = s.text(1);
  r.epoch = s.i64(2);
  r.ts_us = s.i64(3);
  r.user_id = s.text(4);
  r.username = s.text(5);
  r.ip = s.text(6);
  r.action = s.text(7);
  r.target = s.text(8);
  r.result = s.text(9);
  r.reason = s.text(10);
  r.detail = s.text(11);
  r.category = s.text(12);
  r.chain = s.blob(13);
  return r;
}

// HMAC 입력의 row 부분 — 열 순서를 고정한 JSON 배열(UTF-8). NULL 은 "" 로 적는다.
std::string canonical(const Row& r) {
  return json::array({r.seq, r.node_id, r.epoch, r.ts_us, r.user_id, r.username, r.ip, r.action, r.target, r.result,
                      r.reason, r.detail, r.category})
      .dump();
}

std::vector<uint8_t> hmac(const std::vector<uint8_t>& key, const std::vector<uint8_t>& prev, std::string_view body) {
  std::vector<uint8_t> msg(prev);
  msg.insert(msg.end(), body.begin(), body.end());
  std::vector<uint8_t> out(32);
  if (kc_hmac_sha256(key.data(), key.size(), msg.data(), msg.size(), out.data()) != KC_OK)
    throw std::runtime_error(std::string("kcrypto kc_hmac_sha256 실패: ") + kc_last_error());
  return out;
}

json nullable(const std::string& s) { return s.empty() ? json(nullptr) : json(s); }

// r 에 다음 seq 와 chain 을 달아 넣고 last_seq · last_chain 을 옮긴다(잠금은 부르는 쪽이).
void appendRow(sqlite3* db, const std::vector<uint8_t>& key, int64_t& last_seq, std::vector<uint8_t>& last_chain,
               Row& r) {
  r.seq = last_seq + 1;
  r.chain = hmac(key, last_chain, canonical(r));
  Stmt s(db, std::string("INSERT INTO audit(") + kCols + ") VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
  s.bind(1, r.seq).bindText(2, r.node_id).bind(3, r.epoch).bind(4, r.ts_us).bind(5, r.user_id).bind(6, r.username);
  s.bind(7, r.ip).bindText(8, r.action).bind(9, r.target).bindText(10, r.result).bind(11, r.reason);
  s.bind(12, r.detail).bindText(13, r.category).bind(14, r.chain).run();
  last_seq = r.seq;
  last_chain = r.chain;
}

std::optional<AuditCheckpoint> readCheckpoint(sqlite3* db, const std::string& node_id, const char* where,
                                              int64_t seq) {
  Stmt s(db, std::string("SELECT seq, ts_us, rows, chain_head FROM audit_checkpoints ") + where);
  if (seq) s.bind(1, seq);
  if (!s.step()) return std::nullopt;
  AuditCheckpoint cp;
  cp.node_id = node_id;
  cp.seq = s.i64(0);
  cp.ts_us = s.i64(1);
  cp.rows = s.i64(2);
  cp.chain_head = s.blob(3);
  return cp;
}

std::string csvField(const std::string& v) {
  if (v.find_first_of(",\"\r\n") == std::string::npos) return v;
  std::string out = "\"";
  for (char c : v) {
    if (c == '"') out += '"';
    out += c;
  }
  return out + "\"";
}

std::string csvValue(const json& v) {
  if (v.is_null()) return "";
  if (v.is_string()) return csvField(v.get<std::string>());
  return csvField(v.dump());
}

// ---- 조회 조건(AuditQuery) → SQL ----

// 조회가 쓰는 열 식 — audit.db 는 열 그대로, 옛 nvr.db 표는 detail 에 실은 result · reason 과 카탈로그 분류 식이다.
struct QueryCols {
  std::string seq, ts, user_id, username, action, target, result, reason, category;
};

using SqlArg = std::variant<int64_t, std::string>;

struct QuerySql {
  std::string where;  // "WHERE …"
  std::string order;  // "ORDER BY …"
  std::vector<SqlArg> args;
};

// "a, b,,c" → {a, b, c}
std::vector<std::string> splitValues(const std::string& s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i <= s.size()) {
    const size_t j = std::min(s.find(',', i), s.size());
    std::string v = s.substr(i, j - i);
    v.erase(0, v.find_first_not_of(' '));
    v.erase(v.find_last_not_of(' ') + 1);
    if (!v.empty()) out.push_back(std::move(v));
    i = j + 1;
  }
  return out;
}

QuerySql buildQuery(const AuditQuery& q, const QueryCols& c) {
  QuerySql out;
  std::vector<std::string> conds;
  std::vector<SqlArg> filter_args;
  auto anyOf = [&](std::initializer_list<const std::string*> cols, const std::string& raw) {
    const auto vals = splitValues(raw);
    if (vals.empty()) return;
    std::string marks;
    for (size_t i = 0; i < vals.size(); ++i) marks += i ? ",?" : "?";
    std::string cond;
    for (const std::string* col : cols) {
      cond += (cond.empty() ? "" : " OR ") + *col + " IN (" + marks + ")";
      filter_args.insert(filter_args.end(), vals.begin(), vals.end());
    }
    conds.push_back("(" + cond + ")");
  };
  anyOf({&c.username, &c.user_id}, q.user);
  anyOf({&c.action}, q.action);
  anyOf({&c.result}, q.result);
  anyOf({&c.category}, q.category);
  if (!q.target.empty()) {
    conds.push_back("(" + c.target + "=?)");
    filter_args.emplace_back(q.target);
  }
  if (!q.q.empty()) {
    conds.push_back("(instr(lower(COALESCE(" + c.target + ",'')), lower(?))>0 OR instr(lower(COALESCE(" + c.reason +
                    ",'')), lower(?))>0)");
    filter_args.emplace_back(q.q);
    filter_args.emplace_back(q.q);
  }
  out.where = "WHERE 1=1";
  if (q.from_us) {
    out.where += " AND " + c.ts + ">=?";
    out.args.emplace_back(q.from_us);
  }
  if (q.to_us) {
    out.where += " AND " + c.ts + "<?";
    out.args.emplace_back(q.to_us);
  }
  if (!conds.empty()) {
    std::string joined;
    for (const auto& cond : conds) joined += (joined.empty() ? "" : (q.match_any ? " OR " : " AND ")) + cond;
    out.where += " AND (" + joined + ")";
  }
  out.args.insert(out.args.end(), filter_args.begin(), filter_args.end());
  const std::string dir = q.order == "asc" ? " ASC" : " DESC";
  const std::string* key = &c.ts;
  if (q.sort == "seq") key = &c.seq;
  else if (q.sort == "user") key = &c.username;
  else if (q.sort == "action") key = &c.action;
  else if (q.sort == "result") key = &c.result;
  else if (q.sort == "category") key = &c.category;
  out.order = "ORDER BY " + *key + dir + (key == &c.seq ? "" : ", " + c.seq + dir);
  return out;
}

// 카탈로그 표(kCategories)를 SQL CASE 식으로 — 옛 표에는 category 열이 없다.
std::string categorySql(const std::string& action) {
  std::string out = "CASE";
  for (const auto& r : kCategories) {
    const std::string code(r.code);
    out += r.code.back() == '.'
               ? " WHEN substr(" + action + ",1," + std::to_string(code.size()) + ")='" + code + "'"
               : " WHEN " + action + "='" + code + "'";
    out += " THEN '" + std::string(r.category) + "'";
  }
  return out + " ELSE 'config' END";
}

const QueryCols& auditDbCols() {
  static const QueryCols c{"seq", "ts_us", "user_id", "username", "action", "target", "result", "reason", "category"};
  return c;
}

// 옛 표의 detail 은 legacyWrite 의 {result, reason, detail} JSON 이거나 옛 호출부의 문자열(거부 코드)이다.
const QueryCols& legacyCols() {
  static const QueryCols c{"id",
                           "ts_us",
                           "user_id",
                           "username",
                           "action",
                           "target",
                           "COALESCE(NULLIF(CASE WHEN json_valid(detail) THEN json_extract(detail,'$.result') END,''),'ok')",
                           "(CASE WHEN json_valid(detail) THEN json_extract(detail,'$.reason') ELSE detail END)",
                           categorySql("action")};
  return c;
}

// ---- 옛 nvr.db audit 표(옛 생성자) ----

std::vector<uint8_t> legacyBlob(const json& v) {
  if (!v.is_object() || !v.contains("$b64")) return {};
  return nvr::base64Decode(v["$b64"].get<std::string>()).value_or(std::vector<uint8_t>{});
}

std::string legacyStr(const json& v) { return v.is_string() ? v.get<std::string>() : std::string{}; }

std::vector<uint8_t> legacyChain(const std::vector<uint8_t>& key, const std::vector<uint8_t>& prev, const json& r) {
  const std::string body = json::array({r["id"], r["ts_us"], legacyStr(r["user_id"]), legacyStr(r["username"]),
                                        legacyStr(r["action"]), legacyStr(r["target"]), legacyStr(r["detail"]),
                                        legacyStr(r["ip"])})
                               .dump();
  return hmac(key, prev, body);
}

// 앞 행의 chain 을 읽고 새 행을 넣는 사이에 다른 쓰기가 끼지 않도록 한 트랜잭션으로 한다.
void legacyInsert(db::Database& db, const std::vector<uint8_t>& key, const std::string& user_id,
                  const std::string& username, const std::string& action, const std::string& target,
                  const std::string& detail, const std::string& ip) {
  db.transaction([&](db::Database& d) {
    auto last = d.query("SELECT chain FROM audit ORDER BY id DESC LIMIT 1");
    std::vector<uint8_t> prev = last.empty() ? std::vector<uint8_t>{} : legacyBlob(last[0]["chain"]);
    d.exec("INSERT INTO audit(ts_us, user_id, username, action, target, detail, ip) VALUES(?,?,?,?,?,?,?)",
           {nvr::nowUs(), user_id, username, action, target, detail, ip});
    auto row = d.query("SELECT * FROM audit WHERE id=?", {d.lastInsertRowid()})[0];
    auto chain = legacyChain(key, prev, row);
    d.exec("UPDATE audit SET chain=? WHERE id=?", {json{{"$b64", nvr::base64Encode(chain)}}, row["id"]});
  });
}

}  // namespace

bool auditSortValid(const std::string& sort) {
  for (const char* v : {"ts", "seq", "user", "action", "result", "category"})
    if (sort == v) return true;
  return false;
}

std::string auditCategoryOf(const std::string& action) {
  for (const auto& r : kCategories) {
    const bool prefix = r.code.back() == '.';
    if (prefix ? action.rfind(r.code, 0) == 0 : action == r.code) return std::string(r.category);
  }
  return "config";
}

void to_json(json& j, const AuditCheckpoint& c) {
  j = {{"node_id", c.node_id},
       {"seq", c.seq},
       {"rows", c.rows},
       {"chain_head", nvr::hexEncode(c.chain_head)},
       {"ts_us", c.ts_us}};
}

void from_json(const json& j, AuditCheckpoint& c) {
  c.node_id = j.value("node_id", "");
  c.seq = j.at("seq").get<int64_t>();
  c.rows = j.value("rows", int64_t{0});
  c.ts_us = j.value("ts_us", int64_t{0});
  c.chain_head = nvr::hexDecode(j.at("chain_head").get<std::string>()).value_or(std::vector<uint8_t>{});
}

void to_json(json& j, const AuditCapacity& c) {
  j = {{"used_pct", c.used_pct}, {"level", c.level}, {"used_bytes", c.used_bytes}, {"max_bytes", c.max_bytes}};
}

// ---- syslog ----

SyslogCheckpointSink::SyslogCheckpointSink(std::string hostname, Transport transport)
    : hostname_(std::move(hostname)), transport_(std::move(transport)) {}

std::string SyslogCheckpointSink::frame(const std::string& hostname, const AuditCheckpoint& cp) {
  // PRI 109 = facility 13(log audit) × 8 + severity 5(notice). PROCID · STRUCTURED-DATA 는 비움("-").
  const std::string msg = "<109>1 " + nvr::isoUtc(cp.ts_us) + " " + (hostname.empty() ? "-" : hostname) +
                          " nvr-server - audit.checkpoint - " + json(cp).dump();
  return std::to_string(msg.size()) + " " + msg;
}

bool SyslogCheckpointSink::send(const AuditCheckpoint& cp, std::string* error) {
  return transport_(frame(hostname_, cp), error);
}

// ---- AuditLog ----

AuditLog::AuditLog(std::vector<uint8_t> audit_key, AuditOptions options)
    : key_(std::move(audit_key)), opt_(std::move(options)) {
  opt_.retention_days = std::max(opt_.retention_days, 365);
  opt_.perm_retention_days = std::max({opt_.perm_retention_days, 1095, opt_.retention_days});
}

AuditLog::AuditLog(db::Database& db, std::vector<uint8_t> audit_key) : legacy_(&db), key_(std::move(audit_key)) {}

std::unique_ptr<AuditLog> AuditLog::open(const std::filesystem::path& path, std::vector<uint8_t> audit_key,
                                         AuditOptions options) {
  if (audit_key.size() != 32) throw std::invalid_argument("AuditLog: audit_key 는 32바이트다");
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
  std::unique_ptr<AuditLog> log(new AuditLog(std::move(audit_key), std::move(options)));
  const int rc = sqlite3_open_v2(utf8(path).c_str(), &log->db_,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
  if (rc != SQLITE_OK) fail(log->db_, "열기");
  sqlite3_busy_timeout(log->db_, 5000);
  execSql(log->db_, "PRAGMA journal_mode=WAL");
  execSql(log->db_, "PRAGMA synchronous=FULL");
  execSql(log->db_, kSchema);

  const std::string g = "nvr-audit-genesis" + log->opt_.node_id;
  log->genesis_ = hmac(log->key_, {}, g);
  log->last_chain_ = log->genesis_;
  {
    Stmt s(log->db_, "SELECT seq, chain FROM audit ORDER BY seq DESC LIMIT 1");
    if (s.step()) {
      log->last_seq_ = s.i64(0);
      log->last_chain_ = s.blob(1);
    }
  }
  // 앞쪽을 모두 정리한 뒤라면 마지막 체크포인트가 체인의 이음매다. 지운 번호를 다시 쓰지 않게 더 큰 쪽에서 잇는다.
  if (auto cp = readCheckpoint(log->db_, log->opt_.node_id, "ORDER BY seq DESC LIMIT 1", 0)) {
    log->last_cp_seq_ = cp->seq;
    log->last_cp_us_ = cp->ts_us;
    if (cp->seq > log->last_seq_) {
      log->last_seq_ = cp->seq;
      log->last_chain_ = cp->chain_head;
    }
  } else {
    log->last_cp_us_ = log->now();
  }
  log->refreshCapacityLocked();
  log->notified_level_ = log->cap_.level;
  if (log->opt_.background) {
    AuditLog* self = log.get();
    log->worker_ = std::thread([self] {
      std::unique_lock lk(self->stop_mu_);
      while (!self->stop_cv_.wait_for(lk, std::chrono::seconds(1), [self] { return self->stop_; })) {
        lk.unlock();
        try {
          self->tick();
        } catch (const std::exception& e) {
          nvr::log::json({{"level", "error"}, {"event", "audit.tick_failed"}, {"error", e.what()}});
        }
        lk.lock();
      }
    });
  }
  return log;
}

AuditLog::~AuditLog() {
  {
    std::lock_guard lk(stop_mu_);
    stop_ = true;
  }
  stop_cv_.notify_all();
  if (worker_.joinable()) worker_.join();
  try {
    flushDenied(true);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "audit.flush_failed"}, {"error", e.what()}});
  }
  if (db_) sqlite3_close_v2(db_);
  kc_secure_zero(key_.data(), key_.size());
}

int64_t AuditLog::now() const { return opt_.now_us ? opt_.now_us() : nvr::nowUs(); }

void AuditLog::refreshCapacityLocked() {
  const int64_t pages = scalar(db_, "PRAGMA page_count") - scalar(db_, "PRAGMA freelist_count");
  cap_.used_bytes = pages * scalar(db_, "PRAGMA page_size");
  cap_.max_bytes = opt_.max_bytes;
  const int64_t normal = std::max<int64_t>(opt_.max_bytes / 100 * 95, 1);
  cap_.used_pct = static_cast<int>(cap_.used_bytes * 100 / normal);
  cap_.level = cap_.used_pct >= 100 ? "full" : cap_.used_pct >= 90 ? "critical" : cap_.used_pct >= 70 ? "warn" : "ok";
  full_ = cap_.level == "full";
}

bool AuditLog::insertLocked(const AuditEvent& e, const std::string& category, int64_t* seq) {
  // 덮어쓰지 않는다 — 일반 영역이 차면 예약 대상만, 예약 영역까지 차면 아무것도 받지 않는다.
  if (cap_.used_bytes >= opt_.max_bytes || (full_ && !reserved(e.action, category))) return false;
  Row r;
  r.node_id = opt_.node_id;
  r.epoch = opt_.epoch ? opt_.epoch() : 0;
  r.ts_us = now();
  r.user_id = e.user_id;
  r.username = e.username.empty() ? "system" : e.username;
  r.ip = e.ip;
  r.action = e.action;
  r.target = e.target;
  r.result = e.result.empty() ? "ok" : e.result;
  r.reason = e.reason;
  r.detail = e.detail.is_null() ? "" : e.detail.dump();
  r.category = category;
  appendRow(db_, key_, last_seq_, last_chain_, r);
  *seq = r.seq;
  return true;
}

json AuditLog::importLegacy(db::Database& legacy) {
  if (legacy_) return nullptr;
  json rows;
  std::lock_guard lk(mu_);
  int64_t after = 0;
  std::vector<uint8_t> prev;  // 옛 체인에서 마지막으로 옮긴 행의 chain(첫 행의 prev 는 빈 값)
  {
    Stmt s(db_, "SELECT last_id, chain FROM audit_import WHERE source='nvr.db'");
    if (s.step()) {
      after = s.i64(0);
      prev = s.blob(1);
    }
  }
  try {
    rows = legacy.query("SELECT * FROM audit WHERE id>? ORDER BY id", {after});
  } catch (const std::exception&) {
    return nullptr;  // 옛 표가 없다
  }
  if (rows.empty()) return nullptr;

  const int64_t saved_seq = last_seq_;
  const std::vector<uint8_t> saved_chain = last_chain_;
  const int64_t first_seq = last_seq_ + 1;
  int64_t bad = 0;
  json out;
  execSql(db_, "BEGIN IMMEDIATE");
  try {
    for (const auto& lr : rows) {
      const int64_t id = lr["id"].get<int64_t>();
      const auto got = legacyBlob(lr["chain"]);
      if (!bad && got != legacyChain(key_, prev, lr)) bad = id;
      prev = got;
      // 옛 표는 result · reason 을 detail 의 {result, reason, detail} 로 싣거나(옛 생성자) detail 에 거부 코드 문자열을 넣었다.
      Row r;
      r.node_id = opt_.node_id;
      r.ts_us = lr["ts_us"].is_number() ? lr["ts_us"].get<int64_t>() : 0;
      r.user_id = legacyStr(lr["user_id"]);
      r.username = legacyStr(lr["username"]);
      if (r.username.empty()) r.username = "system";
      r.ip = legacyStr(lr["ip"]);
      r.action = legacyStr(lr["action"]);
      r.target = legacyStr(lr["target"]);
      r.result = "ok";
      json inner;
      const std::string d = legacyStr(lr["detail"]);
      const json p = d.empty() ? json() : json::parse(d, nullptr, false);
      if (p.is_object() && p.contains("result") && p.contains("detail") && p.size() <= 3) {
        if (p["result"].is_string() && !p["result"].get<std::string>().empty()) r.result = p["result"].get<std::string>();
        if (p.contains("reason") && p["reason"].is_string()) r.reason = p["reason"].get<std::string>();
        inner = p["detail"];
      } else if (!d.empty() && !p.is_discarded() && p.is_structured()) {
        inner = p;
      } else {
        r.reason = d;
      }
      json detail = inner.is_object() ? inner : inner.is_null() ? json::object() : json{{"value", inner}};
      detail["legacy"] = {{"id", id}, {"chain", nvr::hexEncode(got)}};
      r.detail = detail.dump();
      r.category = auditCategoryOf(r.action);
      appendRow(db_, key_, last_seq_, last_chain_, r);
    }
    const int64_t from_id = rows.front()["id"].get<int64_t>(), to_id = rows.back()["id"].get<int64_t>();
    out = {{"rows", rows.size()},
           {"from_id", from_id},
           {"to_id", to_id},
           {"from_seq", first_seq},
           {"to_seq", last_seq_},
           {"legacy_chain_ok", bad == 0},
           {"first_bad_id", bad ? json(bad) : json(nullptr)},
           {"legacy_chain_head", nvr::hexEncode(prev)}};
    // 옮겨 적은 범위와 옛 체인의 머리 · 검증 결과를 새 체인에 남긴다(용량과 무관하게 — 옮긴 행과 한 트랜잭션).
    Row m;
    m.node_id = opt_.node_id;
    m.epoch = opt_.epoch ? opt_.epoch() : 0;
    m.ts_us = now();
    m.username = "system";
    m.action = "audit.migrate";
    m.target = "nvr.db";
    m.result = bad ? "failed" : "ok";
    if (bad) m.reason = "first_bad_id=" + std::to_string(bad);
    m.detail = out.dump();
    m.category = "audit";
    appendRow(db_, key_, last_seq_, last_chain_, m);
    Stmt s(db_, "INSERT OR REPLACE INTO audit_import(source, last_id, chain) VALUES('nvr.db',?,?)");
    s.bind(1, to_id).bind(2, prev).run();
    execSql(db_, "COMMIT");
  } catch (...) {
    sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    last_seq_ = saved_seq;
    last_chain_ = saved_chain;
    throw;
  }
  refreshCapacityLocked();
  return out;
}

bool AuditLog::write(const AuditEvent& e) {
  if (legacy_) return legacyWrite(e);
  {
    std::lock_guard lk(mu_);
    const std::string category = e.category.empty() ? auditCategoryOf(e.action) : e.category;
    int64_t seq = 0;
    if (!insertLocked(e, category, &seq)) {
      nvr::log::json({{"level", "error"}, {"event", "audit.rejected_full"}, {"action", e.action}});
      return false;
    }
    refreshCapacityLocked();
  }
  afterWrite(true, true);
  return true;
}

void AuditLog::afterWrite(bool level_changed, bool checkpoint_due) {
  if (level_changed) {
    AuditCapacity c;
    std::function<void(const AuditCapacity&)> listener;
    bool up = false;
    {
      std::lock_guard lk(mu_);
      if (cap_.level == notified_level_) {
        level_changed = false;
      } else {
        c = cap_;
        up = levelRank(c.level) > levelRank(notified_level_);
        notified_level_ = c.level;
        listener = cap_listener_;
      }
    }
    if (level_changed) {
      if (up) {
        AuditEvent ev;
        ev.action = c.level == "full" ? "audit.full" : "audit.capacity";
        ev.target = "audit.db";
        ev.reason = c.level == "full" ? "100" : c.level == "critical" ? "90" : "70";
        ev.detail = c;
        write(ev);
      }
      if (listener) listener(c);
    }
  }
  if (checkpoint_due) {
    bool due = false;
    {
      std::lock_guard lk(mu_);
      due = last_seq_ - last_cp_seq_ >= opt_.checkpoint_rows;
    }
    if (due) checkpoint();
  }
}

bool AuditLog::legacyWrite(const AuditEvent& e) {
  // 옛 표에는 result · reason 열이 없어 detail 에 함께 싣는다.
  std::string detail;
  if (!e.detail.is_null() || (!e.result.empty() && e.result != "ok") || !e.reason.empty())
    detail = json{{"result", e.result}, {"reason", e.reason}, {"detail", e.detail}}.dump();
  legacyInsert(*legacy_, key_, e.user_id, e.username, e.action, e.target, detail, e.ip);
  return true;
}

void AuditLog::write(const std::string& user_id, const std::string& username, const std::string& action,
                     const std::string& target, const std::string& detail, const std::string& ip) {
  if (legacy_) return legacyInsert(*legacy_, key_, user_id, username, action, target, detail, ip);
  AuditEvent e;
  e.action = action;
  e.user_id = user_id;
  e.username = username;
  e.ip = ip;
  e.target = target;
  // 옛 호출부는 detail 에 JSON 을 넣거나(바뀐 값) 거부 코드 문자열을 넣었다.
  auto parsed = json::parse(detail, nullptr, false);
  if (!detail.empty() && !parsed.is_discarded() && parsed.is_structured())
    e.detail = std::move(parsed);
  else
    e.reason = detail;
  write(e);
}

void AuditLog::denied(const std::string& user_id, const std::string& username, const std::string& ip,
                      const std::string& target, const std::string& code) {
  const int64_t t = now();
  const std::string key = user_id + '\x1f' + username + '\x1f' + target;
  std::optional<AuditEvent> flush;
  AuditEvent ev;
  {
    std::lock_guard lk(denied_mu_);
    auto it = denied_.find(key);
    if (it != denied_.end() && t - it->second.start_us < kDeniedWindowUs) {
      ++it->second.suppressed;
      return;
    }
    if (it != denied_.end() && it->second.suppressed > 0) {
      flush = it->second.ev;
      flush->detail = bundleDetail(it->second, it->second.suppressed);
    }
    ev.action = "access.denied";
    ev.category = "view";
    ev.user_id = user_id;
    ev.username = username;
    ev.ip = ip;
    ev.target = target;
    ev.result = "denied";
    ev.reason = code;
    denied_[key] = Bundle{t, 0, ev};
  }
  if (flush) write(*flush);
  ev.detail = {{"count", 1}};
  write(ev);
}

json AuditLog::bundleDetail(const Bundle& b, int64_t count) {
  json d = b.ev.detail.is_object() ? b.ev.detail : json::object();
  d["count"] = count;
  d["from_us"] = b.start_us;
  d["to_us"] = b.start_us + kDeniedWindowUs;
  return d;
}

void AuditLog::writeBundled(const std::string& key, const AuditEvent& ev) {
  const int64_t t = now();
  // access.denied 의 키(user \x1f username \x1f target)와 겹치지 않게 앞에 \x1e 를 붙인다.
  const std::string k = '\x1e' + key;
  std::optional<AuditEvent> flush;
  {
    std::lock_guard lk(denied_mu_);
    auto it = denied_.find(k);
    if (it != denied_.end() && t - it->second.start_us < kDeniedWindowUs) {
      ++it->second.suppressed;
      return;
    }
    if (it != denied_.end() && it->second.suppressed > 0) {
      flush = it->second.ev;
      flush->detail = bundleDetail(it->second, it->second.suppressed);
    }
    denied_[k] = Bundle{t, 0, ev};
  }
  if (flush) write(*flush);
  AuditEvent first = ev;
  json d = ev.detail.is_object() ? ev.detail : json::object();
  d["count"] = 1;
  first.detail = std::move(d);
  write(first);
}

void AuditLog::flushDenied(bool all) {
  const int64_t t = now();
  std::vector<AuditEvent> out;
  {
    std::lock_guard lk(denied_mu_);
    for (auto it = denied_.begin(); it != denied_.end();) {
      if (!all && t - it->second.start_us < kDeniedWindowUs) {
        ++it;
        continue;
      }
      if (it->second.suppressed > 0) {
        AuditEvent ev = it->second.ev;
        ev.detail = bundleDetail(it->second, it->second.suppressed);
        out.push_back(std::move(ev));
      }
      it = denied_.erase(it);
    }
  }
  for (const auto& ev : out) write(ev);
}

AuditCapacity AuditLog::capacity() {
  std::lock_guard lk(mu_);
  if (!legacy_) refreshCapacityLocked();
  return cap_;
}

void AuditLog::setCapacityListener(std::function<void(const AuditCapacity&)> fn) {
  std::lock_guard lk(mu_);
  cap_listener_ = std::move(fn);
}

void AuditLog::setCheckpointSink(const std::string& name, std::shared_ptr<IAuditCheckpointSink> sink) {
  std::lock_guard lk(mu_);
  if (sink)
    sinks_[name] = std::move(sink);
  else
    sinks_.erase(name);
}

std::optional<AuditCheckpoint> AuditLog::checkpoint() {
  if (legacy_) return std::nullopt;
  AuditCheckpoint cp;
  std::map<std::string, std::shared_ptr<IAuditCheckpointSink>> sinks;
  {
    std::lock_guard lk(mu_);
    sinks = sinks_;
    // 체크포인트가 자기 행(audit.checkpoint)까지 덮게 행을 먼저 쓰고 그 행의 chain 을 머리로 삼는다 — 그래야 마지막 행
    // 하나를 지워도 드러난다.
    AuditEvent ev;
    ev.action = "audit.checkpoint";
    ev.target = std::to_string(last_seq_ + 1);
    json to = json::array();
    for (const auto& [name, s] : sinks) to.push_back(name);
    ev.detail = {{"to", to}};
    if (!insertLocked(ev, "audit", &cp.seq)) return std::nullopt;
    cp.node_id = opt_.node_id;
    cp.ts_us = now();
    cp.rows = scalar(db_, "SELECT COUNT(*) FROM audit");
    cp.chain_head = last_chain_;
    Stmt s(db_, "INSERT INTO audit_checkpoints(seq, ts_us, rows, chain_head, sent_to) VALUES(?,?,?,?,NULL)");
    s.bind(1, cp.seq).bind(2, cp.ts_us).bind(3, cp.rows).bind(4, cp.chain_head).run();
    last_cp_seq_ = cp.seq;
    last_cp_us_ = cp.ts_us;
    refreshCapacityLocked();
  }
  std::string sent;
  std::vector<std::pair<std::string, std::string>> failures;
  for (const auto& [name, sink] : sinks) {
    std::string err;
    bool ok = false;
    try {
      ok = sink->send(cp, &err);
    } catch (const std::exception& e) {
      err = e.what();
    }
    if (ok) {
      sent += (sent.empty() ? "" : ",") + name;
    } else {
      failures.emplace_back(name, err.empty() ? "send_failed" : err);
    }
  }
  if (!sent.empty()) {
    std::lock_guard lk(mu_);
    Stmt s(db_, "UPDATE audit_checkpoints SET sent_to=? WHERE seq=?");
    s.bind(1, sent).bind(2, cp.seq).run();
  }
  for (const auto& [name, err] : failures) {
    AuditEvent ev;
    ev.action = "audit.checkpoint";
    ev.target = std::to_string(cp.seq);
    ev.result = "failed";
    ev.reason = err;
    ev.detail = {{"to", name}};
    write(ev);
  }
  return cp;
}

std::optional<AuditCheckpoint> AuditLog::latestCheckpoint() {
  if (legacy_) return std::nullopt;
  std::lock_guard lk(mu_);
  return readCheckpoint(db_, opt_.node_id, "ORDER BY seq DESC LIMIT 1", 0);
}

void AuditLog::tick() {
  flushDenied(false);
  if (legacy_) return;
  bool cp_due = false, purge_due = false;
  {
    std::lock_guard lk(mu_);
    const int64_t t = now();
    cp_due = last_seq_ > last_cp_seq_ && t - last_cp_us_ >= opt_.checkpoint_interval_us;
    purge_due = t - last_purge_us_ >= kPurgeEveryUs;
    if (purge_due) last_purge_us_ = t;
  }
  if (cp_due) checkpoint();
  if (purge_due) purge();
}

int64_t AuditLog::purge() {
  if (legacy_) return 0;
  int64_t from = 0, to = 0, n = 0;
  {
    std::lock_guard lk(mu_);
    const int64_t t = now();
    // 체인은 앞쪽에서만 끊을 수 있다 — 아직 보관해야 하는 첫 행 앞까지, 그 안에서 노드 밖으로 보낸 마지막 체크포인트까지.
    Stmt keep(db_, "SELECT MIN(seq) FROM audit WHERE ts_us>=? OR (category='perm' AND ts_us>=?)");
    keep.bind(1, t - int64_t{opt_.retention_days} * kDayUs).bind(2, t - int64_t{opt_.perm_retention_days} * kDayUs);
    const int64_t limit = keep.step() && !keep.isNull(0) ? keep.i64(0) - 1 : last_seq_;
    Stmt cp(db_, "SELECT MAX(seq) FROM audit_checkpoints WHERE seq<=? AND sent_to IS NOT NULL");
    cp.bind(1, limit);
    if (!cp.step() || cp.isNull(0)) return 0;
    to = cp.i64(0);
    Stmt range(db_, "SELECT MIN(seq), COUNT(*) FROM audit WHERE seq<=?");
    range.bind(1, to);
    if (!range.step() || range.i64(1) == 0) return 0;
    from = range.i64(0);
    n = range.i64(1);
    Stmt del(db_, "DELETE FROM audit WHERE seq<=?");
    del.bind(1, to).run();
    refreshCapacityLocked();
  }
  AuditEvent ev;
  ev.action = "audit.purge";
  ev.target = std::to_string(from) + "-" + std::to_string(to);
  ev.reason = "retention";
  ev.detail = {{"from_seq", from}, {"to_seq", to}, {"rows", n}};
  write(ev);
  return n;
}

json AuditLog::verify(int64_t from_seq, int64_t to_seq) {
  json out = {{"ok", true},   {"empty", true}, {"rows", 0},          {"first_seq", 0},
              {"last_seq", 0}, {"first_bad_seq", nullptr}, {"anchor", nullptr}};
  if (legacy_) {
    out["ok"] = verifyChain();
    out["rows"] = legacy_->query("SELECT COUNT(*) AS n FROM audit")[0]["n"];
    out["empty"] = out["rows"] == 0;
    return out;
  }
  // 외부 체크포인트는 잠금 밖에서 읽는다(피어 조회는 네트워크를 탄다).
  std::map<std::string, std::shared_ptr<IAuditCheckpointSink>> sinks;
  {
    std::lock_guard lk(mu_);
    sinks = sinks_;
  }
  std::optional<AuditCheckpoint> anchor;
  std::string source;
  for (const auto& [name, sink] : sinks) {
    std::optional<AuditCheckpoint> cp;
    try {
      cp = sink->latest();
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "warn"}, {"event", "audit.anchor_unavailable"}, {"sink", name}, {"error", e.what()}});
    }
    if (cp && (!anchor || cp->seq > anchor->seq)) {
      anchor = cp;
      source = name;
    }
  }

  std::lock_guard lk(mu_);
  if (!anchor) {
    anchor = readCheckpoint(db_, opt_.node_id, "ORDER BY seq DESC LIMIT 1", 0);
    source = "local";
  }
  int64_t rows = 0, first = 0, last = 0, bad = 0, base_seq = 0;
  std::vector<uint8_t> prev, base_chain;
  Stmt s(db_, std::string("SELECT ") + kCols + " FROM audit WHERE seq>=? AND (?=0 OR seq<=?) ORDER BY seq");
  s.bind(1, from_seq).bind(2, to_seq).bind(3, to_seq);
  while (s.step()) {
    Row r = readRow(s);
    if (rows == 0) {
      first = r.seq;
      // 첫 행의 prev: 1번이면 genesis, 아니면 바로 앞 행(범위 검증) 또는 앞쪽을 정리한 이음매 체크포인트.
      base_seq = r.seq - 1;
      if (r.seq == 1) {
        prev = genesis_;
      } else {
        Stmt p(db_, "SELECT chain FROM audit WHERE seq=?");
        p.bind(1, base_seq);
        if (p.step()) {
          prev = p.blob(0);
        } else if (auto cp = readCheckpoint(db_, opt_.node_id, "WHERE seq=?", base_seq)) {
          prev = cp->chain_head;
        }
      }
      base_chain = prev;
    } else if (r.seq != last + 1) {
      prev.clear();  // seq 빈틈 — 가운데 행 삭제
    }
    ++rows;
    last = r.seq;
    if (prev.empty() || hmac(key_, prev, canonical(r)) != r.chain) {
      bad = r.seq;
      break;
    }
    prev = r.chain;
  }
  out["empty"] = rows == 0;
  out["rows"] = rows;
  out["first_seq"] = first;
  out["last_seq"] = last;
  if (bad) {
    out["ok"] = false;
    out["first_bad_seq"] = bad;
  }
  if (anchor) {
    bool ok = anchor->node_id.empty() || anchor->node_id == opt_.node_id;
    if (ok) {
      Stmt a(db_, "SELECT chain FROM audit WHERE seq=?");
      a.bind(1, anchor->seq);
      if (a.step())
        ok = a.blob(0) == anchor->chain_head;
      else  // 앞쪽을 정리해 그 행이 이음매가 됐으면 이음매의 chain 과 같아야 한다.
        ok = !bad && rows > 0 && anchor->seq == base_seq && base_chain == anchor->chain_head;
    }
    out["anchor"] = {{"seq", anchor->seq}, {"ok", ok}, {"source", source}};
  }
  return out;
}

bool AuditLog::verifyChain() {
  if (legacy_) {
    std::vector<uint8_t> prev;
    for (const auto& r : legacy_->query("SELECT * FROM audit ORDER BY id")) {
      auto got = legacyBlob(r["chain"]);
      if (got != legacyChain(key_, prev, r)) return false;
      prev = std::move(got);
    }
    return true;
  }
  return verify()["ok"].get<bool>();
}

bool AuditLog::selfTest(std::string* detail) {
  AuditEvent probe;
  probe.action = "audit.selftest";
  probe.category = "audit";
  probe.target = "audit.db";
  if (!write(probe)) {
    *detail = "감사 행을 쓸 수 없다(저장소가 가득 찼다)";
    return false;
  }
  bool chain_ok = false;
  if (legacy_) {
    chain_ok = verifyChain();
  } else {
    int64_t last = 0;
    {
      std::lock_guard lk(mu_);
      last = last_seq_;
    }
    chain_ok = verify(std::max<int64_t>(last - 999, 1))["ok"].get<bool>();
  }
  const auto cap = capacity();
  if (!chain_ok) {
    *detail = "감사 체인 확인 실패";
    return false;
  }
  if (!legacy_ && cap.level == "full") {
    *detail = "감사 저장소가 가득 찼다";
    return false;
  }
  *detail = legacy_ ? "쓰기 · 체인 확인" : "쓰기 · 체인 확인 · 용량 " + std::to_string(cap.used_pct) + "% (" + cap.level + ")";
  return true;
}

json AuditLog::rowJson(const json& r) const {
  json out = r;
  out["chain"] = nvr::hexEncode(legacyBlob(r["chain"]));
  return out;
}

json AuditLog::list(const AuditQuery& q) {
  json out = json::array();
  const int limit = std::max(q.limit, 1);
  if (legacy_) {
    const auto sql = buildQuery(q, legacyCols());
    std::vector<json> args;
    for (const auto& a : sql.args) std::visit([&](const auto& v) { args.emplace_back(v); }, a);
    args.emplace_back(limit);
    for (auto& r : legacy_->query("SELECT * FROM audit " + sql.where + " " + sql.order + " LIMIT ?", args))
      out.push_back(rowJson(r));
    return out;
  }
  const auto sql = buildQuery(q, auditDbCols());
  std::lock_guard lk(mu_);
  Stmt s(db_, std::string("SELECT ") + kCols + " FROM audit " + sql.where + " " + sql.order + " LIMIT ?");
  int i = 1;
  for (const auto& a : sql.args) {
    if (const auto* n = std::get_if<int64_t>(&a))
      s.bind(i++, *n);
    else
      s.bindText(i++, std::get<std::string>(a));
  }
  s.bind(i, int64_t{limit});
  while (s.step()) {
    Row r = readRow(s);
    json detail = r.detail.empty() ? json(nullptr) : json::parse(r.detail, nullptr, false);
    if (detail.is_discarded()) detail = r.detail;
    out.push_back({{"seq", r.seq},
                   {"node_id", r.node_id},
                   {"epoch", r.epoch},
                   {"ts_us", r.ts_us},
                   {"user_id", nullable(r.user_id)},
                   {"username", nullable(r.username)},
                   {"ip", nullable(r.ip)},
                   {"action", r.action},
                   {"target", nullable(r.target)},
                   {"result", r.result},
                   {"reason", nullable(r.reason)},
                   {"detail", std::move(detail)},
                   {"category", r.category},
                   {"chain", nvr::hexEncode(r.chain)}});
  }
  return out;
}

json AuditLog::list(int64_t from_us, int64_t to_us, const std::string& user, const std::string& action, int limit) {
  AuditQuery q;
  q.from_us = from_us;
  q.to_us = to_us;
  q.user = user;
  q.action = action;
  q.limit = limit;
  return list(q);
}

std::string AuditLog::exportCsv(const AuditQuery& q, int64_t* rows) {
  static const char* const kHeader[] = {"seq",    "node_id", "epoch",  "ts_us",  "user_id",  "username", "ip",
                                        "action", "target",  "result", "reason", "detail",   "category", "chain"};
  json list_rows = list(q);
  std::string out;
  for (const char* h : kHeader) out += std::string(out.empty() ? "" : ",") + h;
  out += "\r\n";
  for (auto it = list_rows.rbegin(); it != list_rows.rend(); ++it) {
    bool first = true;
    for (const char* h : kHeader) {
      if (!first) out += ',';
      first = false;
      // 옛 표의 행은 seq 대신 id 다.
      const char* key = (std::strcmp(h, "seq") == 0 && !it->contains("seq")) ? "id" : h;
      out += csvValue(it->value(key, json(nullptr)));
    }
    out += "\r\n";
  }
  if (rows) *rows = static_cast<int64_t>(list_rows.size());
  return out;
}

json AuditLog::addInspection(const std::string& inspector, int64_t from_us, int64_t to_us, const std::string& scope,
                             const std::string& result, const std::string& action) {
  if (legacy_) throw std::runtime_error("정기 점검 기록은 audit.db 에만 둔다");
  json row = {{"id", nvr::Uuid::generate().str()},
              {"inspector", inspector},
              {"from_us", from_us},
              {"to_us", to_us},
              {"scope", scope},
              {"result", result},
              {"action", action},
              {"ts_us", now()}};
  std::lock_guard lk(mu_);
  Stmt s(db_,
         "INSERT INTO audit_inspections(id, inspector, from_us, to_us, scope, result, action, ts_us) "
         "VALUES(?,?,?,?,?,?,?,?)");
  s.bindText(1, row["id"].get<std::string>()).bind(2, inspector).bind(3, from_us).bind(4, to_us).bind(5, scope).bind(6, result);
  s.bind(7, action).bind(8, row["ts_us"].get<int64_t>()).run();
  return row;
}

json AuditLog::inspections(int limit) {
  if (legacy_) throw std::runtime_error("정기 점검 기록은 audit.db 에만 둔다");
  json out = json::array();
  std::lock_guard lk(mu_);
  Stmt s(db_,
         "SELECT id, inspector, from_us, to_us, scope, result, action, ts_us FROM audit_inspections "
         "ORDER BY ts_us DESC LIMIT ?");
  s.bind(1, int64_t{std::max(limit, 1)});
  while (s.step())
    out.push_back({{"id", s.text(0)},
                   {"inspector", nullable(s.text(1))},
                   {"from_us", s.i64(2)},
                   {"to_us", s.i64(3)},
                   {"scope", nullable(s.text(4))},
                   {"result", nullable(s.text(5))},
                   {"action", nullable(s.text(6))},
                   {"ts_us", s.i64(7)}});
  return out;
}

// ---- kcrypto 실패 감사 ----

namespace {
std::atomic<AuditLog*> g_crypto_audit{nullptr};

void recordCryptoFailure(const char* action, const char* what_key, const char* what, int rc, bool bundled) {
  const std::string code = kcRcName(rc);
  const char* state = "UNKNOWN";
  switch (kc_get_state()) {
    case KC_STATE_POWER_OFF: state = "POWER_OFF"; break;
    case KC_STATE_SELF_TEST: state = "SELF_TEST"; break;
    case KC_STATE_APPROVED: state = "APPROVED"; break;
    case KC_STATE_ERROR: state = "ERROR"; break;
  }
  const std::string why = kc_last_error();
  nvr::log::json({{"level", kc_get_state() == KC_STATE_ERROR ? "critical" : "error"},
                  {"event", action},
                  {what_key, what},
                  {"code", code},
                  {"module_state", state},
                  {"error", why}});
  AuditLog* audit = g_crypto_audit.load();
  if (!audit) return;
  AuditEvent ev;
  ev.action = action;
  ev.target = what;
  ev.result = "failed";
  ev.reason = code;
  ev.detail = {{what_key, what}, {"code", code}, {"rc", rc}, {"module_state", state}};
  try {
    if (bundled)
      audit->writeBundled(std::string(action) + "|" + what, ev);
    else
      audit->write(ev);
  } catch (const std::exception& e) {
    // 모듈이 ERROR 면 감사 체인(HMAC)도 계산할 수 없다 — 위의 로그가 남는다.
    nvr::log::json({{"level", "critical"}, {"event", "audit.crypto_failure_unrecorded"}, {"action", action},
                    {"error", e.what()}});
  }
}
}  // namespace

std::string kcRcName(int rc) {
  switch (rc) {
    case KC_OK: return "KC_OK";
    case KC_ERR_STATE: return "KC_ERR_STATE";
    case KC_ERR_PARAM: return "KC_ERR_PARAM";
    case KC_ERR_AUTH: return "KC_ERR_AUTH";
    case KC_ERR_SELFTEST: return "KC_ERR_SELFTEST";
    case KC_ERR_ENTROPY: return "KC_ERR_ENTROPY";
  }
  return "rc=" + std::to_string(rc);
}

void setCryptoFailureAudit(AuditLog* audit) { g_crypto_audit = audit; }

int cryptoCheck(const char* op, int rc) {
  if (rc != KC_OK) recordCryptoFailure("crypto.op_failed", "op", op, rc, true);
  return rc;
}

int keygenCheck(const char* kind, int rc) {
  if (rc != KC_OK) recordCryptoFailure("crypto.keygen_failed", "kind", kind, rc, false);
  return rc;
}

}  // namespace nvr::server::auth
