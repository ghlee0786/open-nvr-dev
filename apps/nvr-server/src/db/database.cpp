#include "db/database.h"

#include <sqlite3.h>

#include <algorithm>
#include <set>
#include <stdexcept>
#include <utility>

#include "db/migrate.h"
#include "nvrcore/dto.h"
#include "nvrcore/encoding.h"
#include "nvrcore/time.h"

namespace nvr::server::db {

using nlohmann::json;

namespace {

// 복제 대상(PRD R7.4). user_login · exports · upgrade_tasks · cluster_state · camera_runtime 은 노드 로컬.
const std::vector<std::string> kReplicated = {
    "cameras",  "regions",      "groups",        "group_members",   "users",          "roles",
    "user_roles", "layouts",    "event_targets", "settings",        "password_history", "sessions",
    "user_lockout", "epoch_history", "repl_conflicts", "maps", "event_rules",
    "bookmarks", "retention_holds", "hold_status",  // 북마크 · 잠금 의도(R7.5, 0517)
    "recording_locations"};                         // 녹화 위치(R7.5, 0519 — Active 가 기록)

// cameras 의 노드 로컬 열 — 노드마다 따로 재는 값이라 복제하지 않는다(R7.4). camera_runtime 에 미러한다.
const std::vector<std::string> kCameraLocalCols = {"time_offset_ms", "probe_state", "probed_us"};
// rtsp_cache 만 바뀐 cameras 쓰기는 카메라마다 이 간격에 1건까지만 oplog 에 남긴다(R7.4 — 재연결마다 다시 적히는 값).
constexpr int64_t kRtspCacheLogIntervalUs = 60'000'000;

bool isCameraLocalCol(const std::string& c) {
  return std::find(kCameraLocalCols.begin(), kCameraLocalCols.end(), c) != kCameraLocalCols.end();
}

nlohmann::json withoutCameraLocal(const std::string& table, nlohmann::json row) {
  if (table == "cameras" && row.is_object())
    for (const auto& c : kCameraLocalCols) row.erase(c);
  return row;
}

// PK 가 없는 복제 표의 복제 키 — password_history 는 (user_id, created_us)(색인 password_history_user).
const std::map<std::string, std::vector<std::string>> kKeyOverride = {{"password_history", {"user_id", "created_us"}}};

// loadSnapshot 뒤에는 oplog 를 비우므로 lastSeq 의 바닥을 따로 둔다.
constexpr const char* kBaseSeqKey = "oplog_base_seq";
constexpr const char* kEpochKey = "epoch";

std::string quoteId(const std::string& id) { return "\"" + id + "\""; }

[[noreturn]] void fail(sqlite3* db, const std::string& what) {
  const std::string msg = "nvr.db " + what + ": " + (db ? sqlite3_errmsg(db) : "열리지 않음");
  if (db && (sqlite3_errcode(db) & 0xff) == SQLITE_CONSTRAINT) throw ConstraintViolation(msg);
  throw std::runtime_error(msg);
}

class Stmt {
 public:
  Stmt(sqlite3* db, const std::string& sql) : db_(db) {
    if (sqlite3_prepare_v2(db, sql.c_str(), static_cast<int>(sql.size()), &st_, nullptr) != SQLITE_OK)
      fail(db, "prepare(" + sql + ")");
  }
  ~Stmt() { sqlite3_finalize(st_); }
  Stmt(const Stmt&) = delete;
  Stmt& operator=(const Stmt&) = delete;

  void bind(int i, const json& v) {
    int rc = SQLITE_OK;
    switch (v.type()) {
      case json::value_t::null:
      case json::value_t::discarded:
        rc = sqlite3_bind_null(st_, i);
        break;
      case json::value_t::boolean:
        rc = sqlite3_bind_int64(st_, i, v.get<bool>() ? 1 : 0);
        break;
      case json::value_t::number_integer:
      case json::value_t::number_unsigned:
        rc = sqlite3_bind_int64(st_, i, v.get<int64_t>());
        break;
      case json::value_t::number_float:
        rc = sqlite3_bind_double(st_, i, v.get<double>());
        break;
      case json::value_t::string: {
        const auto& s = v.get_ref<const std::string&>();
        rc = sqlite3_bind_text(st_, i, s.data(), static_cast<int>(s.size()), SQLITE_TRANSIENT);
        break;
      }
      case json::value_t::binary: {
        const auto& b = v.get_binary();
        rc = sqlite3_bind_blob(st_, i, b.data(), static_cast<int>(b.size()), SQLITE_TRANSIENT);
        break;
      }
      case json::value_t::object:
        if (v.size() == 1 && v.contains("$b64") && v["$b64"].is_string()) {
          auto bytes = nvr::base64Decode(v["$b64"].get<std::string>());
          if (!bytes) throw std::invalid_argument("nvr.db: $b64 값이 base64 가 아니다");
          rc = sqlite3_bind_blob(st_, i, bytes->data(), static_cast<int>(bytes->size()), SQLITE_TRANSIENT);
          break;
        }
        [[fallthrough]];
      case json::value_t::array: {
        // JSON 열에 객체를 그대로 넘긴 경우 — 문자열로 저장한다.
        auto s = v.dump();
        rc = sqlite3_bind_text(st_, i, s.data(), static_cast<int>(s.size()), SQLITE_TRANSIENT);
        break;
      }
    }
    if (rc != SQLITE_OK) fail(db_, "bind");
  }

  void bindAll(const std::vector<json>& params) {
    for (size_t i = 0; i < params.size(); ++i) bind(static_cast<int>(i + 1), params[i]);
  }

  // SQLITE_ROW 면 true, DONE 이면 false
  bool step() {
    int rc = sqlite3_step(st_);
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    fail(db_, "step");
  }

  json row() const {
    json r = json::object();
    int n = sqlite3_column_count(st_);
    for (int i = 0; i < n; ++i) {
      const char* name = sqlite3_column_name(st_, i);
      switch (sqlite3_column_type(st_, i)) {
        case SQLITE_INTEGER:
          r[name] = static_cast<int64_t>(sqlite3_column_int64(st_, i));
          break;
        case SQLITE_FLOAT:
          r[name] = sqlite3_column_double(st_, i);
          break;
        case SQLITE_TEXT:
          r[name] = std::string(reinterpret_cast<const char*>(sqlite3_column_text(st_, i)),
                                static_cast<size_t>(sqlite3_column_bytes(st_, i)));
          break;
        case SQLITE_BLOB: {
          auto p = static_cast<const uint8_t*>(sqlite3_column_blob(st_, i));
          auto n_bytes = static_cast<size_t>(sqlite3_column_bytes(st_, i));
          r[name] = {{"$b64", nvr::base64Encode(std::span<const uint8_t>(p, n_bytes))}};
          break;
        }
        default:
          r[name] = nullptr;
      }
    }
    return r;
  }

 private:
  sqlite3* db_;
  sqlite3_stmt* st_ = nullptr;
};

void execScript(sqlite3* db, const char* sql) {
  char* err = nullptr;
  if (sqlite3_exec(db, sql, nullptr, nullptr, &err) != SQLITE_OK) {
    std::string msg = err ? err : "?";
    sqlite3_free(err);
    throw std::runtime_error(std::string("nvr.db 실행 실패: ") + msg);
  }
}

std::string pkWhere(const std::vector<std::string>& pk) {
  std::string w;
  for (size_t i = 0; i < pk.size(); ++i) w += (i ? " AND " : "") + quoteId(pk[i]) + "=?";
  return w;
}

std::vector<json> pkValues(const std::string& table, const std::vector<std::string>& pk_cols, const json& pk) {
  std::vector<json> vals;
  for (const auto& k : pk_cols) {
    if (!pk.is_object() || !pk.contains(k) || pk[k].is_null())
      throw std::invalid_argument("nvr.db: " + table + " PK 가 없다: " + k);
    vals.push_back(pk[k]);
  }
  return vals;
}

json parseMaybe(const json& v) {
  if (v.is_string()) return json::parse(v.get<std::string>(), nullptr, false);
  return v;
}

}  // namespace

void to_json(json& j, const OplogEntry& e) {
  j = {{"seq", e.seq},
       {"epoch", e.epoch},
       {"ts_us", e.ts_us},
       {"table", e.table},
       {"op", e.op},
       {"pk", e.pk},
       {"json", e.row},
       {"schema_version", e.schema_version},
       {"class", e.cls},
       {"origin", e.origin.empty() ? json(nullptr) : json(e.origin)}};
}

void from_json(const json& j, OplogEntry& e) {
  e = OplogEntry{};
  e.seq = j.value("seq", int64_t{0});
  e.epoch = j.value("epoch", int64_t{0});
  e.ts_us = j.value("ts_us", int64_t{0});
  e.table = j.value("table", std::string{});
  e.op = j.value("op", std::string{});
  if (auto it = j.find("pk"); it != j.end()) e.pk = parseMaybe(*it);
  if (auto it = j.find("json"); it != j.end()) e.row = parseMaybe(*it);
  // 옛 판 노드가 보낸 항목에는 아래 키가 없다 — 판 0 · normal · origin 없음.
  if (auto it = j.find("schema_version"); it != j.end() && it->is_number_integer()) e.schema_version = it->get<int64_t>();
  if (auto it = j.find("class"); it != j.end() && it->is_string()) e.cls = it->get<std::string>();
  if (auto it = j.find("origin"); it != j.end() && it->is_string()) e.origin = it->get<std::string>();
}

std::unique_ptr<Database> Database::open(const std::filesystem::path& path) {
  std::unique_ptr<Database> d(new Database());
  // UTF-8 경로 — Windows 의 path::string() 은 ANSI 라 한글 폴더에서 깨진다.
  auto u8 = path.u8string();
  std::string p(u8.begin(), u8.end());
  if (sqlite3_open_v2(p.c_str(), &d->db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                      nullptr) != SQLITE_OK)
    fail(d->db_, "열기(" + p + ")");
  sqlite3_busy_timeout(d->db_, 5000);
  execScript(d->db_, "PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; PRAGMA foreign_keys=OFF;");
  d->migrate();
  d->loadTableInfo();
  d->seed();
  return d;
}

Database::~Database() {
  if (db_) sqlite3_close_v2(db_);
}

sqlite3* Database::handle() { return db_; }
std::recursive_mutex& Database::mutex() { return mu_; }

const std::vector<std::string>& Database::replicatedTables() { return kReplicated; }

const std::vector<std::string>& Database::configTables() {
  static const std::vector<std::string> t = {"cameras", "regions",    "groups",  "group_members", "users",
                                             "roles",   "user_roles", "layouts", "event_targets", "settings", "maps", "event_rules"};
  return t;
}

int64_t Database::schemaVersion() {
  int64_t v = 0;
  for (const auto& m : builtinMigrations()) v = std::max<int64_t>(v, m.id);
  return v;
}

std::string Database::classify(const std::string& table, const std::string& op, const json& row_or_pk) {
  // 권한 · 접근을 줄이는 변경(PRD R7.4 보안 분류). 표 이름 · settings 키는 여기 한곳에만 둔다.
  static const std::set<std::string> kSecurityTables = {"users", "roles", "user_roles", "password_history",
                                                        "user_lockout", "retention_holds"};
  static const std::set<std::string> kSecuritySettings = {"security_policy", "mgmt_terminals", "perm_epoch", "netfilter",
                                                          "camera_subnets"};
  auto set = [&](const char* col) { return row_or_pk.is_object() && row_or_pk.contains(col) && !row_or_pk[col].is_null(); };
  bool security = kSecurityTables.count(table) > 0;
  if (table == "sessions") security = op == "delete" || set("revoked_us") || set("locked_us");
  // 실패 계수만 올리는 쓰기 · 잠금 해제는 접근을 줄이지 않는다 — 잠그는 쓰기만(계정 존재가 응답으로 드러나지 않게, 카드 A)
  if (table == "user_lockout")
    security = op != "delete" && set("locked_until_us") && row_or_pk["locked_until_us"].is_number() &&
               row_or_pk["locked_until_us"].get<int64_t>() > 0;
  if (table == "settings")
    security = set("key") && row_or_pk["key"].is_string() && kSecuritySettings.count(row_or_pk["key"].get<std::string>()) > 0;
  return security ? "security" : "normal";
}

void Database::migrate() {
  std::lock_guard lk(mu_);
  applyMigrations(db_, builtinMigrations());
}

void Database::seed() {
  using nvr::dto::CameraRule;
  using nvr::dto::RoleProfile;
  namespace perm = nvr::perm;
  auto profile = [](std::string id, std::string name, std::vector<std::string> global, uint32_t allow_all) {
    RoleProfile p;
    p.id = std::move(id);
    p.name = std::move(name);
    p.builtin = true;
    p.global = std::move(global);
    if (allow_all) p.camera_rules.push_back(CameraRule{"all", "", allow_all, 0});
    return p;
  };
  // PRD R8.3 기본 프로파일 — 관리자와 감사자는 나눈다(직무 분리).
  const RoleProfile roles[] = {
      profile("role-sysadmin", "시스템관리자", perm::kGlobalAll, perm::ALL),
      profile("role-secadmin", "보안관리자", {"user.manage", "role.manage", "audit.view"}, 0),
      profile("role-operator", "운영자", {},
              perm::LIVE | perm::PLAYBACK | perm::EXPORT | perm::PTZ | perm::EVENT | perm::BOOKMARK),
      profile("role-monitor", "관제요원", {}, perm::LIVE | perm::PTZ | perm::EVENT),
      profile("role-auditor", "감사자", {"audit.view"}, 0),
  };
  transaction([&](Database&) {
    for (const auto& r : roles)
      exec("INSERT OR IGNORE INTO roles(id, name, builtin, profile) VALUES(?, ?, 1, ?)",
           {r.id, r.name, json(r).dump()});
  });
}

void Database::loadTableInfo() {
  std::lock_guard lk(mu_);
  for (const auto& t : kReplicated) {
    TableInfo ti;
    std::vector<std::pair<int64_t, std::string>> pk;
    for (const auto& c : query("PRAGMA table_info(" + quoteId(t) + ")")) {
      ti.cols.push_back(c["name"].get<std::string>());
      if (auto n = c["pk"].get<int64_t>(); n > 0) pk.emplace_back(n, c["name"].get<std::string>());
    }
    std::sort(pk.begin(), pk.end());
    for (auto& [n, name] : pk) ti.pk.push_back(name);
    if (auto it = kKeyOverride.find(t); ti.pk.empty() && it != kKeyOverride.end()) ti.pk = it->second;
    tables_[t] = std::move(ti);
  }
}

const Database::TableInfo& Database::info(const std::string& table) const {
  auto it = tables_.find(table);
  if (it == tables_.end()) throw std::invalid_argument("nvr.db: 복제 테이블이 아니다: " + table);
  return it->second;
}

std::vector<json> Database::query(const std::string& sql, const std::vector<json>& params) {
  std::lock_guard lk(mu_);
  Stmt st(db_, sql);
  st.bindAll(params);
  std::vector<json> rows;
  while (st.step()) rows.push_back(st.row());
  return rows;
}

int Database::exec(const std::string& sql, const std::vector<json>& params) {
  std::lock_guard lk(mu_);
  Stmt st(db_, sql);
  st.bindAll(params);
  while (st.step()) {
  }
  return sqlite3_changes(db_);
}

int64_t Database::lastInsertRowid() {
  std::lock_guard lk(mu_);
  return sqlite3_last_insert_rowid(db_);
}

void Database::transaction(const std::function<void(Database&)>& fn) {
  std::vector<Change> fire;
  int64_t hook_seq = 0;
  bool hook_security = false;
  std::function<void(int64_t, bool)> hook;
  {
    std::lock_guard lk(mu_);
    if (depth_ > 0) {
      fn(*this);
      return;
    }
    execScript(db_, "BEGIN IMMEDIATE");
    depth_ = 1;
    try {
      fn(*this);
      execScript(db_, "COMMIT");
    } catch (...) {
      depth_ = 0;
      pending_.clear();
      hook_seq_ = 0;
      hook_security_ = false;
      sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
      throw;
    }
    depth_ = 0;
    fire.swap(pending_);
    hook_seq = std::exchange(hook_seq_, 0);
    hook_security = std::exchange(hook_security_, false);
    if (hook_seq > 0) hook = commit_hook_;
  }
  notify(fire);
  // 잠금 밖 — 반동기 확인을 기다리는 동안 다른 쓰기 · 읽기를 막지 않는다(R7.4).
  if (hook) hook(hook_seq, hook_security);
}

void Database::setCommitHook(std::function<void(int64_t, bool)> hook) {
  std::lock_guard lk(mu_);
  commit_hook_ = std::move(hook);
}

void Database::writeRow(const std::string& table, const json& row) {
  const auto& ti = info(table);
  if (!row.is_object()) throw std::invalid_argument("nvr.db: 행은 객체여야 한다");
  std::vector<std::string> cols;
  std::vector<json> vals;
  for (const auto& [k, v] : row.items()) {
    if (std::find(ti.cols.begin(), ti.cols.end(), k) == ti.cols.end())
      throw std::invalid_argument("nvr.db: " + table + " 에 없는 열: " + k);
    cols.push_back(k);
    vals.push_back(v);
  }

  // ON CONFLICT DO UPDATE 는 INSERT 쪽 NOT NULL 검사에 먼저 걸리므로, 일부 열만 고치는 경우를 위해 UPDATE 를 먼저 한다.
  const auto key = pkValues(table, ti.pk, row);
  std::vector<json> set_vals;
  std::string set;
  for (size_t i = 0; i < cols.size(); ++i) {
    if (std::find(ti.pk.begin(), ti.pk.end(), cols[i]) != ti.pk.end()) continue;
    set += (set.empty() ? "" : ",") + quoteId(cols[i]) + "=?";
    set_vals.push_back(vals[i]);
  }
  if (!set.empty()) {
    set_vals.insert(set_vals.end(), key.begin(), key.end());
    if (exec("UPDATE " + quoteId(table) + " SET " + set + " WHERE " + pkWhere(ti.pk), set_vals) > 0) return;
  } else if (!query("SELECT 1 AS x FROM " + quoteId(table) + " WHERE " + pkWhere(ti.pk), key).empty()) {
    return;
  }
  std::string sql = "INSERT INTO " + quoteId(table) + "(", qs;
  for (size_t i = 0; i < cols.size(); ++i) {
    sql += (i ? "," : "") + quoteId(cols[i]);
    qs += i ? ",?" : "?";
  }
  exec(sql + ") VALUES(" + qs + ")", vals);
}

void Database::deleteRow(const std::string& table, const json& pk) {
  const auto& ti = info(table);
  exec("DELETE FROM " + quoteId(table) + " WHERE " + pkWhere(ti.pk), pkValues(table, ti.pk, pk));
}

json Database::row(const std::string& table, const json& pk) {
  std::lock_guard lk(mu_);
  return readRow(table, pk);
}

json Database::readRow(const std::string& table, const json& pk) {
  const auto& ti = info(table);
  auto rows = query("SELECT * FROM " + quoteId(table) + " WHERE " + pkWhere(ti.pk), pkValues(table, ti.pk, pk));
  return rows.empty() ? json(nullptr) : rows[0];
}

void Database::appendOplog(const OplogEntry& e) {
  exec("INSERT OR REPLACE INTO oplog(seq, epoch, ts_us, \"table\", op, pk, json, schema_version, class, origin) "
       "VALUES(?,?,?,?,?,?,?,?,?,?)",
       {e.seq, e.epoch, e.ts_us, e.table, e.op, e.pk.dump(), e.row.dump(), e.schema_version, e.cls,
        e.origin.empty() ? json(nullptr) : json(e.origin)});
}

namespace {

OplogEntry localEntry(int64_t seq, int64_t epoch, const std::string& table, const std::string& op, const json& pk,
                      const json& row) {
  OplogEntry e;
  e.seq = seq;
  e.epoch = epoch;
  e.ts_us = nvr::nowUs();
  e.table = table;
  e.op = op;
  e.pk = pk;
  e.row = row;
  e.schema_version = Database::schemaVersion();
  e.cls = Database::classify(table, op, op == "delete" ? pk : row);
  return e;
}

}  // namespace

void Database::setOplogWriter(std::function<bool()> is_writer) {
  std::lock_guard lk(mu_);
  oplog_writer_ = std::move(is_writer);
}

void Database::setClock(std::function<int64_t()> now_us) {
  std::lock_guard lk(mu_);
  clock_ = std::move(now_us);
}

void Database::upsert(const std::string& table, const json& row) {
  transaction([&](Database&) {
    json pk = json::object();
    for (const auto& k : info(table).pk) pk[k] = row[k];
    // 따르는 상태(Standby · Syncing · Candidate)는 행만 바꾸고 항목을 남기지 않는다(H2 C4 — 다음 복제 항목이 덮는다)
    bool log = !oplog_writer_ || oplog_writer_();
    // 프라이버시 마스크가 바뀌는 카메라 쓰기는 보안 분류(R7.4 — 보기 범위를 줄이거나 넓힌다, 리뷰2 fffa MINOR)
    bool mask_changed = false;
    if (table == "cameras" && row.is_object() && row.contains("privacy_masks")) {
      const json old = readRow(table, pk);
      mask_changed = (old.is_object() ? old.value("privacy_masks", json()) : json()) != row["privacy_masks"];
    }
    if (table == "cameras" && row.is_object()) {
      // 복제할 열 가운데 무엇이 바뀌는가 — PK · updated_us · 노드 로컬 열은 세지 않는다.
      std::vector<std::string> changed;
      for (const auto& [k, v] : row.items())
        if (k != "id" && k != "updated_us" && !isCameraLocalCol(k)) changed.push_back(k);
      if (changed.empty()) {
        log = false;  // 노드 로컬 열만 — 항목 없음
      } else if (log && changed.size() == 1 && changed[0] == "rtsp_cache") {
        const json old = readRow(table, pk);
        const int64_t now = clock_ ? clock_() : nvr::nowUs();
        const std::string id = pk.value("id", "");
        auto last = rtsp_cache_logged_us_.find(id);
        const json was = old.is_object() ? parseMaybe(old.value("rtsp_cache", json())) : json();
        const json now_cache = parseMaybe(row["rtsp_cache"]);
        // 채널의 SDP 가 지워졌는가(invalidateSdp) — 1분 억제를 넘어 바로 남긴다(새 Active 가 옛 SDP 로 시작하지 않게).
        bool sdp_dropped = false;
        if (was.is_object())
          for (const auto& [ch, v] : was.items())
            if (v.is_object() && v.contains("sdp") &&
                !(now_cache.is_object() && now_cache.contains(ch) && now_cache[ch].is_object() && now_cache[ch].contains("sdp")))
              sdp_dropped = true;
        if (was == now_cache)
          log = false;  // 값이 같다
        else if (!sdp_dropped && last != rtsp_cache_logged_us_.end() && now - last->second < kRtspCacheLogIntervalUs)
          log = false;  // 1분 안 — 행만 바꾼다
        else
          rtsp_cache_logged_us_[id] = now;
      }
      json local = json::object();
      for (const auto& c : kCameraLocalCols)
        if (row.contains(c)) local[c] = row[c];
      if (!local.empty()) {
        std::string cols = "camera_id,updated_us", qs = "?,?", set = "updated_us=excluded.updated_us";
        std::vector<json> params = {pk["id"], nvr::nowUs()};
        for (const auto& [c, v] : local.items()) {
          cols += "," + c;
          qs += ",?";
          set += "," + c + "=excluded." + c;
          params.push_back(v);
        }
        exec("INSERT INTO camera_runtime(" + cols + ") VALUES(" + qs + ") ON CONFLICT(camera_id) DO UPDATE SET " + set,
             params);
      }
    }
    writeRow(table, row);
    if (!log) {
      pending_.push_back({table, "upsert", pk});
      return;
    }
    // 일부 열만 고친 경우에도 복제 쪽이 같은 행을 갖도록 oplog 에는 쓴 뒤의 행 전체를 남긴다(노드 로컬 열은 뺀다).
    auto e = localEntry(lastSeq() + 1, epoch(), table, "upsert", pk, withoutCameraLocal(table, readRow(table, pk)));
    if (mask_changed) e.cls = "security";
    appendOplog(e);
    hook_seq_ = e.seq;
    hook_security_ = hook_security_ || e.cls == "security";
    pending_.push_back({table, "upsert", pk});
  });
}

void Database::remove(const std::string& table, const json& pk) {
  transaction([&](Database&) {
    json key = json::object();
    for (const auto& k : info(table).pk) key[k] = pkValues(table, {k}, pk)[0];
    deleteRow(table, key);
    if (table == "cameras") exec("DELETE FROM camera_runtime WHERE camera_id = ?", {key["id"]});
    if (oplog_writer_ && !oplog_writer_()) {
      pending_.push_back({table, "delete", key});
      return;
    }
    const auto e = localEntry(lastSeq() + 1, epoch(), table, "delete", key, nullptr);
    appendOplog(e);
    hook_seq_ = e.seq;
    hook_security_ = hook_security_ || e.cls == "security";
    pending_.push_back({table, "delete", key});
  });
}

int64_t Database::lastSeq() {
  std::lock_guard lk(mu_);
  auto r = query("SELECT MAX(seq) AS s FROM oplog");
  int64_t s = r[0]["s"].is_null() ? 0 : r[0]["s"].get<int64_t>();
  auto base = localGet(kBaseSeqKey);
  return std::max<int64_t>(s, base.empty() ? 0 : std::stoll(base));
}

int64_t Database::epoch() {
  auto v = localGet(kEpochKey);
  return v.empty() ? 0 : std::stoll(v);
}

void Database::setEpoch(int64_t epoch) { localSet(kEpochKey, std::to_string(epoch)); }

std::vector<OplogEntry> Database::oplogAfter(int64_t seq, int limit) {
  std::vector<OplogEntry> out;
  for (const auto& r : query("SELECT seq, epoch, ts_us, \"table\", op, pk, json, schema_version, class, origin "
                             "FROM oplog WHERE seq > ? "
                             "ORDER BY seq LIMIT ?",
                             {seq, limit})) {
    OplogEntry e;
    e.seq = r["seq"].get<int64_t>();
    e.epoch = r["epoch"].is_null() ? 0 : r["epoch"].get<int64_t>();
    e.ts_us = r["ts_us"].is_null() ? 0 : r["ts_us"].get<int64_t>();
    e.table = r["table"].get<std::string>();
    e.op = r["op"].get<std::string>();
    e.pk = parseMaybe(r["pk"]);
    e.row = parseMaybe(r["json"]);
    e.schema_version = r["schema_version"].is_null() ? 0 : r["schema_version"].get<int64_t>();
    e.cls = r["class"].is_string() ? r["class"].get<std::string>() : "normal";
    e.origin = r["origin"].is_string() ? r["origin"].get<std::string>() : "";
    out.push_back(std::move(e));
  }
  return out;
}

void Database::applyReplicated(const OplogEntry& e) {
  if (e.schema_version > schemaVersion()) throw SchemaBehind(e.schema_version, schemaVersion());
  transaction([&](Database&) {
    if (e.op == "upsert") {
      if (!e.row.is_object()) throw std::invalid_argument("nvr.db: oplog upsert 에 행이 없다");
      writeRow(e.table, e.row);
    } else if (e.op == "delete") {
      deleteRow(e.table, e.pk);
      // 지운 사용자의 노드 로컬 로그인 · 잠금 기록(시각 · IP — 개인정보)도 이 노드에서 지운다(S12)
      if (e.table == "users" && e.pk.is_object() && e.pk.contains("id"))
        for (const char* t : {"user_login", "user_lockout"}) exec(std::string("DELETE FROM ") + t + " WHERE user_id=?", {e.pk["id"]});
    } else {
      throw std::invalid_argument("nvr.db: 모르는 oplog op: " + e.op);
    }
    appendOplog(e);  // 받은 판 · 분류 · origin 그대로
    pending_.push_back({e.table, e.op, e.pk});
  });
}

void Database::applyAsLocal(const OplogEntry& e, const std::string& origin) {
  if (e.schema_version > schemaVersion()) throw SchemaBehind(e.schema_version, schemaVersion());
  transaction([&](Database&) {
    json pk = json::object();
    if (e.op == "upsert") {
      if (!e.row.is_object()) throw std::invalid_argument("nvr.db: oplog upsert 에 행이 없다");
      writeRow(e.table, e.row);
      for (const auto& k : info(e.table).pk) pk[k] = e.row[k];
    } else if (e.op == "delete") {
      for (const auto& k : info(e.table).pk) pk[k] = pkValues(e.table, {k}, e.pk)[0];
      deleteRow(e.table, pk);
    } else {
      throw std::invalid_argument("nvr.db: 모르는 oplog op: " + e.op);
    }
    auto local = localEntry(lastSeq() + 1, epoch(), e.table, e.op, pk, e.op == "upsert" ? readRow(e.table, pk) : json());
    local.origin = origin;
    appendOplog(local);
    pending_.push_back({e.table, e.op, pk});
  });
}

bool Database::hasOrigin(const std::string& origin) {
  return !query("SELECT 1 AS x FROM oplog WHERE origin = ? LIMIT 1", {origin}).empty();
}

int64_t Database::oplogBaseSeq() {
  const auto v = localGet(kBaseSeqKey);
  return v.empty() ? 0 : std::stoll(v);
}

int Database::pruneOplog(int64_t min_age_us, int64_t min_keep, int64_t max_rows) {
  int removed = 0;
  transaction([&](Database&) {
    const int64_t last = lastSeq();
    const auto old = query("SELECT MAX(seq) AS s FROM oplog WHERE ts_us < ?", {nvr::nowUs() - min_age_us});
    if (old.empty() || old[0]["s"].is_null()) return;
    int64_t cut = std::min(old[0]["s"].get<int64_t>(), last - std::max<int64_t>(min_keep, 0));
    if (max_rows > 0) {
      const auto low = query("SELECT MIN(seq) AS s FROM oplog");
      if (!low.empty() && !low[0]["s"].is_null()) cut = std::min(cut, low[0]["s"].get<int64_t>() - 1 + max_rows);
    }
    if (cut <= oplogBaseSeq()) return;
    removed = exec("DELETE FROM oplog WHERE seq <= ?", {cut});
    localSet(kBaseSeqKey, std::to_string(cut));
  });
  return removed;
}

json Database::snapshot() {
  std::lock_guard lk(mu_);
  json tables = json::object();
  for (const auto& t : kReplicated) {
    json rows = json::array();
    for (auto& r : query("SELECT * FROM " + quoteId(t))) rows.push_back(withoutCameraLocal(t, std::move(r)));
    tables[t] = std::move(rows);
  }
  return {{"seq", lastSeq()}, {"epoch", epoch()}, {"tables", std::move(tables)}};
}

void Database::loadSnapshot(const json& snap) {
  transaction([&](Database&) {
    const json& tables = snap.at("tables");
    for (const auto& t : kReplicated) {
      exec("DELETE FROM " + quoteId(t));
      if (auto it = tables.find(t); it != tables.end())
        for (const auto& row : *it) writeRow(t, row);
      pending_.push_back({t, "snapshot", nullptr});
    }
    // cameras 의 노드 로컬 열은 내 값(camera_runtime)으로 되돌린다 — 스냅숏에는 없다.
    exec("UPDATE cameras SET time_offset_ms = r.time_offset_ms, probe_state = r.probe_state, probed_us = r.probed_us "
         "FROM camera_runtime AS r WHERE r.camera_id = cameras.id");
    // 스냅숏 이후의 oplog 를 그대로 이어 받도록 seq · epoch 를 원본에 맞춘다.
    exec("DELETE FROM oplog");
    localSet(kBaseSeqKey, std::to_string(snap.value("seq", int64_t{0})));
    setEpoch(std::max(epoch(), snap.value("epoch", int64_t{0})));  // 작은 epoch 의 스냅숏이 epoch 를 되돌리지 않는다
  });
}

int Database::subscribe(std::function<void(const Change&)> fn) {
  std::lock_guard lk(subs_mu_);
  int id = next_sub_++;
  subs_[id] = std::move(fn);
  return id;
}

void Database::unsubscribe(int id) {
  std::lock_guard lk(subs_mu_);
  subs_.erase(id);
}

void Database::notify(const std::vector<Change>& changes) {
  if (changes.empty()) return;
  std::vector<std::function<void(const Change&)>> subs;
  {
    std::lock_guard lk(subs_mu_);
    for (const auto& [id, fn] : subs_) subs.push_back(fn);
  }
  for (const auto& c : changes)
    for (const auto& fn : subs) {
      try {
        fn(c);
      } catch (...) {
        // 구독자의 실패가 쓰기(이미 커밋됨)를 되돌리지 않는다.
      }
    }
}

std::string Database::localGet(const std::string& key) {
  auto r = query("SELECT value FROM cluster_state WHERE key=?", {key});
  if (r.empty() || r[0]["value"].is_null()) return {};
  return r[0]["value"].get<std::string>();
}

void Database::localSet(const std::string& key, const std::string& value) {
  exec("INSERT INTO cluster_state(key, value) VALUES(?, ?) ON CONFLICT(key) DO UPDATE SET value=excluded.value",
       {key, value});
}

}  // namespace nvr::server::db
