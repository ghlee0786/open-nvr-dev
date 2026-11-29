#include "nvrstore/event_index.h"

#include <sqlite3.h>

#include <charconv>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <variant>

namespace nvr::store {

namespace {

constexpr int64_t kDayUs = 86'400'000'000;

constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS events (id TEXT PRIMARY KEY, camera_id TEXT, type TEXT, severity INTEGER, start_us INTEGER, end_us INTEGER,
                     source TEXT, data TEXT, snapshot_path TEXT, clip_path TEXT, acked_by TEXT, acked_us INTEGER);
CREATE INDEX IF NOT EXISTS ev_time ON events(start_us); CREATE INDEX IF NOT EXISTS ev_cam_time ON events(camera_id, start_us);
)SQL";

[[noreturn]] void fail(sqlite3* db, const char* what) {
  throw std::runtime_error(std::string("events: ") + what + " 실패 — " + sqlite3_errmsg(db));
}

void exec(sqlite3* db, const char* sql) {
  char* err = nullptr;
  if (sqlite3_exec(db, sql, nullptr, nullptr, &err) != SQLITE_OK) {
    std::string msg = std::string("events: SQL 실행 실패 — ") + (err ? err : "?");
    sqlite3_free(err);
    throw std::runtime_error(msg);
  }
}

// recindex.cpp 의 Stmt 와 같은 모양(이 파일이 쓰는 것만). 두 DB 가 공유하는 내부 헤더가 없어 따로 둔다.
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
  // "" 은 NULL 로 넣는다(문자열 기본값 "" 은 DB NULL 과 같다).
  Stmt& bind(int i, const std::string& v) {
    if (v.empty()) {
      sqlite3_bind_null(s_, i);
    } else {
      sqlite3_bind_text(s_, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
    }
    return *this;
  }
  Stmt& bindNull(int i) {
    sqlite3_bind_null(s_, i);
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
  int i32(int c) { return sqlite3_column_int(s_, c); }
  std::string text(int c) {
    const auto* p = sqlite3_column_text(s_, c);
    return p ? std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(sqlite3_column_bytes(s_, c))) : "";
  }

 private:
  sqlite3* db_;
  sqlite3_stmt* s_ = nullptr;
};

std::string utf8(const std::filesystem::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

constexpr const char* kEventCols =
    "id,camera_id,type,severity,start_us,end_us,source,data,snapshot_path,clip_path,acked_by,acked_us";
nvr::dto::Event readEvent(Stmt& s) {
  nvr::dto::Event e;
  e.id = s.text(0);
  e.camera_id = s.text(1);
  e.type = s.text(2);
  e.severity = s.i32(3);
  e.start_us = s.i64(4);
  e.end_us = s.i64(5);
  e.source = s.text(6);
  if (!s.isNull(7)) e.data = nlohmann::json::parse(s.text(7), nullptr, false);
  if (e.data.is_discarded()) e.data = nullptr;
  e.snapshot_path = s.text(8);
  e.clip_path = s.text(9);
  e.acked_by = s.text(10);
  e.acked_us = s.i64(11);
  return e;
}

}  // namespace

std::unique_ptr<EventIndex> EventIndex::open(const std::filesystem::path& path) {
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
  sqlite3* db = nullptr;
  const int rc = sqlite3_open_v2(utf8(path).c_str(), &db,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
  std::unique_ptr<EventIndex> idx(new EventIndex(db));  // 실패해도 db 를 닫게 먼저 감싼다
  if (rc != SQLITE_OK) fail(db, "열기");
  sqlite3_busy_timeout(db, 5000);
  // 이벤트는 다시 만들 수 없지만 전원이 나갈 때 마지막 몇 건을 잃는 것은 받아들인다(커밋마다 fsync 하지 않는다).
  exec(db, "PRAGMA journal_mode=WAL");
  exec(db, "PRAGMA synchronous=NORMAL");
  exec(db, kSchema);
  return idx;
}

EventIndex::~EventIndex() { sqlite3_close_v2(db_); }

void EventIndex::setInsertListener(std::function<void(const nvr::dto::Event&)> fn) {
  std::lock_guard lk(listener_mu_);
  listener_ = std::move(fn);
}

void EventIndex::setAckListener(std::function<void(const nvr::dto::Event&)> fn) {
  std::lock_guard lk(listener_mu_);
  ack_listener_ = std::move(fn);
}

void EventIndex::insert(const nvr::dto::Event& ev) {
  {
    std::lock_guard lk(mu_);
    insertLocked(ev);
  }
  std::function<void(const nvr::dto::Event&)> fn;
  {
    std::lock_guard lk(listener_mu_);
    fn = listener_;
  }
  if (fn) fn(ev);
}

void EventIndex::insertLocked(const nvr::dto::Event& ev) {
  Stmt s(db_, std::string("INSERT OR REPLACE INTO events(") + kEventCols + ") VALUES(?,?,?,?,?,?,?,?,?,?,?,?)");
  s.bind(1, ev.id)
      .bind(2, ev.camera_id)
      .bind(3, ev.type)
      .bind(4, ev.severity)
      .bind(5, ev.start_us)
      .bind(6, ev.end_us)
      .bind(7, ev.source)
      .bind(8, ev.data.is_null() ? std::string() : ev.data.dump())
      .bind(9, ev.snapshot_path)
      .bind(10, ev.clip_path)
      .bind(11, ev.acked_by);
  // 확인 여부는 acked_us IS NOT NULL 로 본다.
  if (ev.acked_us != 0) {
    s.bind(12, ev.acked_us);
  } else {
    s.bindNull(12);
  }
  s.run();
}

std::vector<nvr::dto::Event> EventIndex::withSnapshot(const std::string& camera_id, int64_t from_us, int64_t to_us,
                                                      int limit) {
  std::lock_guard lk(mu_);
  Stmt q(db_, std::string("SELECT ") + kEventCols +
                  " FROM events WHERE camera_id=? AND snapshot_path IS NOT NULL AND start_us>=? AND start_us<?"
                  " ORDER BY start_us LIMIT ?");
  q.bind(1, camera_id).bind(2, from_us).bind(3, to_us).bind(4, static_cast<int64_t>(limit));
  std::vector<nvr::dto::Event> out;
  while (q.step()) out.push_back(readEvent(q));
  return out;
}

bool EventIndex::setSnapshotPath(const std::string& id, const std::string& path) {
  std::lock_guard lk(mu_);
  Stmt s(db_, "UPDATE events SET snapshot_path=? WHERE id=?");
  s.bind(1, path).bind(2, id).run();
  return sqlite3_changes(db_) > 0;
}

std::optional<nvr::dto::Event> EventIndex::byId(const std::string& id) {
  std::lock_guard lk(mu_);
  Stmt q(db_, std::string("SELECT ") + kEventCols + " FROM events WHERE id=?");
  q.bind(1, id);
  if (!q.step()) return std::nullopt;
  return readEvent(q);
}

namespace {

using Param = std::variant<int64_t, std::string>;

// search · facets 가 같이 쓰는 WHERE(cursor 빼고)
std::string whereOf(const EventIndex::Query& q, std::vector<Param>& params) {
  params = {q.from_us, q.to_us};
  std::string sql = " WHERE start_us>=? AND start_us<?";
  auto inList = [&](const char* col, const std::vector<std::string>& vals) {
    if (vals.empty()) return;
    sql += std::string(" AND ") + col + " IN (";
    for (size_t i = 0; i < vals.size(); ++i) {
      sql += i ? ",?" : "?";
      params.emplace_back(vals[i]);
    }
    sql += ")";
  };
  inList("camera_id", q.cameras);
  inList("type", q.types);
  if (q.min_severity) {
    sql += " AND severity>=?";
    params.emplace_back(int64_t{*q.min_severity});
  }
  if (q.acked) sql += *q.acked ? " AND acked_us IS NOT NULL" : " AND acked_us IS NULL";
  if (q.tod_from_s || q.tod_to_s) {
    // 하루 중 시각(초) — 현지 시각 = UTC + tz_offset_min
    const std::string tod =
        "(((start_us/1000000+" + std::to_string(int64_t{q.tz_offset_min} * 60) + ")%86400+86400)%86400)";
    if (q.tod_from_s && q.tod_to_s) {
      sql += *q.tod_from_s <= *q.tod_to_s ? " AND " + tod + ">=? AND " + tod + "<?"
                                          : " AND (" + tod + ">=? OR " + tod + "<?)";
      params.emplace_back(int64_t{*q.tod_from_s});
      params.emplace_back(int64_t{*q.tod_to_s});
    } else if (q.tod_from_s) {
      sql += " AND " + tod + ">=?";
      params.emplace_back(int64_t{*q.tod_from_s});
    } else {
      sql += " AND " + tod + "<?";
      params.emplace_back(int64_t{*q.tod_to_s});
    }
  }
  if (q.dow_mask & 0x7f) {
    // 현지 날짜 수(1970-01-01 = 목요일) → 월 0 … 일 6
    const std::string dow =
        "((((start_us/1000000+" + std::to_string(int64_t{q.tz_offset_min} * 60) + ")/86400)%7+7+3)%7)";
    sql += " AND ((?>>" + dow + ")&1)=1";
    params.emplace_back(int64_t{q.dow_mask & 0x7f});
  }
  return sql;
}

void bindAll(Stmt& s, const std::vector<Param>& params) {
  for (size_t i = 0; i < params.size(); ++i) std::visit([&](const auto& v) { s.bind(static_cast<int>(i + 1), v); }, params[i]);
}

}  // namespace

EventIndex::Facets EventIndex::facets(const Query& q) {
  std::vector<Param> params;
  const std::string hour = "((((start_us/1000000+" + std::to_string(int64_t{q.tz_offset_min} * 60) + ")%86400)+86400)%86400)/3600";
  const std::string sql = "SELECT " + hour + ", type, COUNT(*) FROM events" + whereOf(q, params) + " GROUP BY 1, 2";
  std::lock_guard lk(mu_);
  Stmt s(db_, sql);
  bindAll(s, params);
  Facets out;
  while (s.step()) {
    const int64_t n = s.i64(2);
    const int64_t h = s.i64(0);
    out.total += n;
    if (h >= 0 && h < 24) out.hour[static_cast<size_t>(h)] += n;
    out.type[s.text(1)] += n;
  }
  return out;
}

std::pair<std::vector<nvr::dto::Event>, std::string> EventIndex::search(const Query& q) {
  std::vector<Param> params;
  std::string sql = std::string("SELECT ") + kEventCols + " FROM events" + whereOf(q, params);
  if (!q.cursor.empty()) {
    // 커서 = "<start_us>:<id>" — 앞 쪽 마지막 행의 정렬 키
    const size_t colon = q.cursor.find(':');
    int64_t cs = 0;
    if (colon == std::string::npos ||
        std::from_chars(q.cursor.data(), q.cursor.data() + colon, cs).ptr != q.cursor.data() + colon)
      throw std::invalid_argument("events: 잘못된 커서");
    sql += " AND (start_us<? OR (start_us=? AND id<?))";
    params.emplace_back(cs);
    params.emplace_back(cs);
    params.emplace_back(q.cursor.substr(colon + 1));
  }
  const int limit = q.limit > 0 ? q.limit : 100;
  sql += " ORDER BY start_us DESC, id DESC LIMIT ?";
  params.emplace_back(int64_t{limit} + 1);

  std::lock_guard lk(mu_);
  Stmt s(db_, sql);
  bindAll(s, params);
  std::vector<nvr::dto::Event> out;
  while (s.step()) out.push_back(readEvent(s));
  std::string next;
  if (out.size() > static_cast<size_t>(limit)) {
    out.resize(static_cast<size_t>(limit));
    next = std::to_string(out.back().start_us) + ":" + out.back().id;
  }
  return {std::move(out), std::move(next)};
}

bool EventIndex::ack(const std::string& id, const std::string& user, int64_t ts_us, const std::string& memo) {
  nvr::dto::Event acked;  // 처음 확인이면 알릴 값(id 가 비면 알리지 않는다)
  {
    std::lock_guard lk(mu_);
    nlohmann::json data = nlohmann::json::object();
    std::string camera_id;
    bool first = false;
    {
      Stmt q(db_, "SELECT data, camera_id, acked_us FROM events WHERE id=?");
      q.bind(1, id);
      if (!q.step()) return false;
      if (!q.isNull(0)) {
        auto d = nlohmann::json::parse(q.text(0), nullptr, false);
        if (d.is_object()) data = std::move(d);
      }
      camera_id = q.text(1);
      first = q.i64(2) == 0;
    }
    if (!memo.empty()) data["ack_memo"] = memo;
    Stmt(db_, "UPDATE events SET acked_by=?, acked_us=?, data=? WHERE id=?")
        .bind(1, user)
        .bind(2, ts_us)
        .bind(3, data.empty() ? std::string() : data.dump())
        .bind(4, id)
        .run();
    if (sqlite3_changes(db_) == 0) return false;
    if (first) {
      acked.id = id;
      acked.camera_id = camera_id;
      acked.acked_by = user;
      acked.acked_us = ts_us;
    }
  }
  if (!acked.id.empty()) {
    std::function<void(const nvr::dto::Event&)> fn;
    {
      std::lock_guard lk(listener_mu_);
      fn = ack_listener_;
    }
    if (fn) fn(acked);
  }
  return true;
}

std::vector<std::string> EventIndex::cameras() {
  std::lock_guard lk(mu_);
  Stmt q(db_, "SELECT DISTINCT camera_id FROM events WHERE camera_id IS NOT NULL");
  std::vector<std::string> out;
  while (q.step()) out.push_back(q.text(0));
  return out;
}

std::vector<std::tuple<int64_t, std::string, std::string, int>> EventIndex::marks(const std::string& camera_id,
                                                                                   int64_t from_us, int64_t to_us) {
  std::lock_guard lk(mu_);
  Stmt q(db_,
         "SELECT start_us,type,id,severity FROM events WHERE camera_id=? AND start_us>=? AND start_us<? "
         "ORDER BY start_us, id");
  q.bind(1, camera_id).bind(2, from_us).bind(3, to_us);
  std::vector<std::tuple<int64_t, std::string, std::string, int>> out;
  while (q.step()) out.emplace_back(q.i64(0), q.text(1), q.text(2), q.i32(3));
  return out;
}

std::map<std::string, int> EventIndex::calendar(const std::string& camera_id, int year, int month,
                                                int tz_offset_min) {
  using namespace std::chrono;
  const year_month ym{std::chrono::year{year}, std::chrono::month{static_cast<unsigned>(month)}};
  if (!ym.ok()) throw std::invalid_argument("events: 잘못된 연월");
  const unsigned last_day = static_cast<unsigned>(year_month_day_last{ym / last}.day());
  const int64_t offset_us = int64_t{tz_offset_min} * 60'000'000;

  std::lock_guard lk(mu_);
  std::map<std::string, int> out;
  for (unsigned d = 1; d <= last_day; ++d) {
    // 현지 날짜의 0시 = 그 날짜의 UTC 0시 − 오프셋
    const int64_t ds = duration_cast<microseconds>(sys_days{ym / std::chrono::day{d}}.time_since_epoch()).count() -
                       offset_us;
    Stmt e(db_, "SELECT COUNT(*) FROM events WHERE camera_id=? AND start_us>=? AND start_us<?");
    e.bind(1, camera_id).bind(2, ds).bind(3, ds + kDayUs);
    e.step();
    char key[16];
    std::snprintf(key, sizeof key, "%04d-%02d-%02u", year, month, d);
    out[key] = e.i32(0);
  }
  return out;
}

}  // namespace nvr::store
