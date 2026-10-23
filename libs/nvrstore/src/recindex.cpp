#include "nvrstore/recindex.h"

#include <sqlite3.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <variant>

namespace nvr::store {

namespace {

constexpr int64_t kSpanGapUs = 2'000'000;  // 이어진 세그먼트로 보는 간격 상한(미만)
constexpr int64_t kDayUs = 86'400'000'000;

// PRD R2.3 그대로. 다시 열 때를 위해 IF NOT EXISTS 만 더했다.
constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS volumes   (id INTEGER PRIMARY KEY, path TEXT UNIQUE, role TEXT CHECK(role IN('record','event')), max_use_pct INTEGER DEFAULT 95, reserve_gb INTEGER DEFAULT 20, state TEXT);
CREATE TABLE IF NOT EXISTS keys      (id INTEGER PRIMARY KEY, camera_id TEXT, day TEXT, suite INTEGER, wrapped BLOB, kek_id TEXT, created_us INTEGER, UNIQUE(camera_id, day));
CREATE TABLE IF NOT EXISTS rec_files (id INTEGER PRIMARY KEY, camera_id TEXT, stream INTEGER, volume_id INTEGER, path TEXT, key_id INTEGER,
                        start_us INTEGER, end_us INTEGER, size INTEGER, state TEXT CHECK(state IN('open','closed','damaged')), locked INTEGER DEFAULT 0);
CREATE TABLE IF NOT EXISTS segments  (id INTEGER PRIMARY KEY, camera_id TEXT, stream INTEGER, file_id INTEGER, seg_no INTEGER,
                        start_us INTEGER, end_us INTEGER, offset INTEGER, length INTEGER, frames INTEGER,
                        kind INTEGER,          -- 1=continuous 2=schedule 3=event 4=manual
                        has_event INTEGER DEFAULT 0, keyframes BLOB);   -- keyframes: [(i64 ts_us, u64 offset)] 리틀 엔디언 배열
CREATE INDEX IF NOT EXISTS seg_cam_time ON segments(camera_id, stream, start_us);
CREATE TABLE IF NOT EXISTS spans     (camera_id TEXT, stream INTEGER, start_us INTEGER, end_us INTEGER, kind INTEGER, PRIMARY KEY(camera_id, stream, start_us));
CREATE TABLE IF NOT EXISTS events    (id TEXT PRIMARY KEY, camera_id TEXT, type TEXT, severity INTEGER, start_us INTEGER, end_us INTEGER,
                        source TEXT, data TEXT, snapshot_path TEXT, clip_path TEXT, acked_by TEXT, acked_us INTEGER);
CREATE INDEX IF NOT EXISTS ev_time ON events(start_us); CREATE INDEX IF NOT EXISTS ev_cam_time ON events(camera_id, start_us);
CREATE TABLE IF NOT EXISTS bookmarks (id TEXT PRIMARY KEY, camera_id TEXT, start_us INTEGER, end_us INTEGER, title TEXT, note TEXT, created_by TEXT, locked INTEGER);
)SQL";

[[noreturn]] void fail(sqlite3* db, const char* what) {
  throw std::runtime_error(std::string("recindex: ") + what + " 실패 — " + sqlite3_errmsg(db));
}

void exec(sqlite3* db, const char* sql) {
  char* err = nullptr;
  if (sqlite3_exec(db, sql, nullptr, nullptr, &err) != SQLITE_OK) {
    std::string msg = std::string("recindex: SQL 실행 실패 — ") + (err ? err : "?");
    sqlite3_free(err);
    throw std::runtime_error(msg);
  }
}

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
  // "" 은 NULL 로 넣는다(계약: 문자열 기본값 "" 은 DB NULL 과 같다).
  Stmt& bind(int i, const std::string& v) {
    if (v.empty()) {
      sqlite3_bind_null(s_, i);
    } else {
      sqlite3_bind_text(s_, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
    }
    return *this;
  }
  Stmt& bindBlob(int i, const std::vector<uint8_t>& v) {
    sqlite3_bind_blob(s_, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
    return *this;
  }
  Stmt& bindNull(int i) {
    sqlite3_bind_null(s_, i);
    return *this;
  }
  // 행이 있으면 true, 끝이면 false.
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
  std::vector<uint8_t> blob(int c) {
    const auto* p = static_cast<const uint8_t*>(sqlite3_column_blob(s_, c));
    return p ? std::vector<uint8_t>(p, p + sqlite3_column_bytes(s_, c)) : std::vector<uint8_t>{};
  }

 private:
  sqlite3* db_;
  sqlite3_stmt* s_ = nullptr;
};

// BEGIN IMMEDIATE … COMMIT. commit 전에 예외로 나가면 되돌린다.
class Tx {
 public:
  explicit Tx(sqlite3* db) : db_(db) { exec(db_, "BEGIN IMMEDIATE"); }
  ~Tx() {
    if (!done_) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
  }
  void commit() {
    exec(db_, "COMMIT");
    done_ = true;
  }

 private:
  sqlite3* db_;
  bool done_ = false;
};

std::string utf8(const std::filesystem::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

std::vector<uint8_t> encodeKeyframes(const std::vector<std::pair<int64_t, uint64_t>>& kf) {
  std::vector<uint8_t> out(kf.size() * 16);
  for (size_t i = 0; i < kf.size(); ++i) {
    const uint64_t ts = static_cast<uint64_t>(kf[i].first), off = kf[i].second;
    for (int b = 0; b < 8; ++b) {
      out[i * 16 + b] = static_cast<uint8_t>(ts >> (8 * b));
      out[i * 16 + 8 + b] = static_cast<uint8_t>(off >> (8 * b));
    }
  }
  return out;
}

std::vector<std::pair<int64_t, uint64_t>> decodeKeyframes(const std::vector<uint8_t>& blob) {
  std::vector<std::pair<int64_t, uint64_t>> kf(blob.size() / 16);
  for (size_t i = 0; i < kf.size(); ++i) {
    uint64_t ts = 0, off = 0;
    for (int b = 7; b >= 0; --b) {
      ts = (ts << 8) | blob[i * 16 + b];
      off = (off << 8) | blob[i * 16 + 8 + b];
    }
    kf[i] = {static_cast<int64_t>(ts), off};
  }
  return kf;
}

constexpr const char* kKeyCols = "id,camera_id,day,suite,wrapped,kek_id,created_us";
KeyRow readKey(Stmt& s) {
  return KeyRow{s.i64(0), s.text(1), s.text(2), s.i32(3), s.blob(4), s.text(5), s.i64(6)};
}

constexpr const char* kFileCols = "id,camera_id,stream,volume_id,path,key_id,start_us,end_us,size,state,locked";
FileRow readFile(Stmt& s) {
  return FileRow{s.i64(0), s.text(1), s.i32(2), s.i64(3), s.text(4),  s.i64(5),
                 s.i64(6), s.i64(7),  s.i64(8), s.text(9), s.i32(10)};
}

constexpr const char* kSegCols =
    "id,camera_id,stream,file_id,seg_no,start_us,end_us,\"offset\",length,frames,kind,has_event,keyframes";
SegmentRow readSegment(Stmt& s) {
  return SegmentRow{s.i64(0), s.text(1), s.i32(2),  s.i64(3),  s.i64(4),  s.i64(5),
                    s.i64(6), s.i64(7),  s.i64(8),  s.i64(9),  s.i32(10), s.i32(11),
                    decodeKeyframes(s.blob(12))};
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

// 시각 순으로 이어 붙여 spans 를 만든다(간격 < 2초 · 같은 kind).
void rebuildSpans(sqlite3* db, const std::string& cam, int stream, int64_t from_start, int64_t to_start) {
  Stmt q(db,
         "SELECT start_us,end_us,kind FROM segments WHERE camera_id=? AND stream=? AND start_us>=? AND start_us<=? "
         "ORDER BY start_us");
  q.bind(1, cam).bind(2, stream).bind(3, from_start).bind(4, to_start);
  std::vector<SpanRow> out;
  while (q.step()) {
    const int64_t s = q.i64(0), e = q.i64(1);
    const int kind = q.i32(2);
    if (!out.empty() && out.back().kind == kind && s - out.back().end_us < kSpanGapUs) {
      out.back().end_us = std::max(out.back().end_us, e);
    } else {
      out.push_back(SpanRow{cam, stream, s, e, kind});
    }
  }
  for (const auto& sp : out) {
    Stmt ins(db, "INSERT INTO spans(camera_id,stream,start_us,end_us,kind) VALUES(?,?,?,?,?)");
    ins.bind(1, sp.camera_id).bind(2, sp.stream).bind(3, sp.start_us).bind(4, sp.end_us).bind(5, sp.kind).run();
  }
}

}  // namespace

std::unique_ptr<RecIndex> RecIndex::open(const std::filesystem::path& path) {
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
  sqlite3* db = nullptr;
  const int rc = sqlite3_open_v2(utf8(path).c_str(), &db,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
  std::unique_ptr<RecIndex> idx(new RecIndex(db));  // 실패해도 db 를 닫게 먼저 감싼다
  if (rc != SQLITE_OK) fail(db, "열기");
  sqlite3_busy_timeout(db, 5000);
  // WAL + synchronous=NORMAL: 커밋마다 fsync 하지 않고 체크포인트 때 모아 동기화한다(PRD 의 묶음 커밋 대신).
  // 커밋한 내용은 바로 조회되고, 전원이 나가면 마지막 커밋 몇 개만 잃는다(복구 스캔이 다시 넣는다).
  exec(db, "PRAGMA journal_mode=WAL");
  exec(db, "PRAGMA synchronous=NORMAL");
  exec(db, kSchema);
  return idx;
}

RecIndex::~RecIndex() { sqlite3_close_v2(db_); }

int64_t RecIndex::ensureVolume(const std::filesystem::path& path, const std::string& role) {
  std::lock_guard lk(mu_);
  const std::string p = utf8(path);
  Stmt(db_, "INSERT OR IGNORE INTO volumes(path,role) VALUES(?,?)").bind(1, p).bind(2, role).run();
  Stmt q(db_, "SELECT id FROM volumes WHERE path=?");
  q.bind(1, p);
  if (!q.step()) fail(db_, "볼륨 조회");
  return q.i64(0);
}

// ---------------------------------------------------------------- keys

std::optional<KeyRow> RecIndex::keyFor(const std::string& camera_id, const std::string& day) {
  std::lock_guard lk(mu_);
  Stmt q(db_, std::string("SELECT ") + kKeyCols + " FROM keys WHERE camera_id=? AND day=?");
  q.bind(1, camera_id).bind(2, day);
  if (!q.step()) return std::nullopt;
  return readKey(q);
}

std::optional<KeyRow> RecIndex::keyById(int64_t id) {
  std::lock_guard lk(mu_);
  Stmt q(db_, std::string("SELECT ") + kKeyCols + " FROM keys WHERE id=?");
  q.bind(1, id);
  if (!q.step()) return std::nullopt;
  return readKey(q);
}

int64_t RecIndex::insertKey(const KeyRow& row) {
  std::lock_guard lk(mu_);
  Stmt(db_, "INSERT INTO keys(camera_id,day,suite,wrapped,kek_id,created_us) VALUES(?,?,?,?,?,?)")
      .bind(1, row.camera_id)
      .bind(2, row.day)
      .bind(3, row.suite)
      .bindBlob(4, row.wrapped)
      .bind(5, row.kek_id)
      .bind(6, row.created_us)
      .run();
  return sqlite3_last_insert_rowid(db_);
}

void RecIndex::deleteKey(int64_t id) {
  std::lock_guard lk(mu_);
  Stmt(db_, "DELETE FROM keys WHERE id=?").bind(1, id).run();
}

// ---------------------------------------------------------------- rec_files

int64_t RecIndex::createFile(const FileRow& row) {
  std::lock_guard lk(mu_);
  Tx tx(db_);
  // file_id 는 AEAD 논스의 앞 8바이트라 지운 뒤에도 다시 쓰면 안 된다. 스키마(INTEGER PRIMARY KEY)만으로는
  // 가장 큰 행을 지우면 rowid 가 재사용되므로, 지금까지 준 최댓값을 PRAGMA user_version 에 남긴다.
  Stmt hw(db_, "PRAGMA user_version");
  hw.step();
  Stmt mx(db_, "SELECT IFNULL(MAX(id),0) FROM rec_files");
  mx.step();
  const int64_t id = std::max(hw.i64(0), mx.i64(0)) + 1;
  Stmt(db_,
       "INSERT INTO rec_files(id,camera_id,stream,volume_id,path,key_id,start_us,end_us,size,state,locked) "
       "VALUES(?,?,?,?,?,?,?,?,?,?,?)")
      .bind(1, id)
      .bind(2, row.camera_id)
      .bind(3, row.stream)
      .bind(4, row.volume_id)
      .bind(5, row.path)
      .bind(6, row.key_id)
      .bind(7, row.start_us)
      .bind(8, row.end_us)
      .bind(9, row.size)
      .bind(10, row.state)
      .bind(11, row.locked)
      .run();
  exec(db_, ("PRAGMA user_version=" + std::to_string(id)).c_str());
  tx.commit();
  return id;
}

void RecIndex::updateFile(int64_t id, int64_t end_us, int64_t size, const std::string& state) {
  std::lock_guard lk(mu_);
  Stmt(db_, "UPDATE rec_files SET end_us=?, size=?, state=? WHERE id=?")
      .bind(1, end_us)
      .bind(2, size)
      .bind(3, state)
      .bind(4, id)
      .run();
}

std::vector<FileRow> RecIndex::files(std::optional<std::string> state) {
  std::lock_guard lk(mu_);
  Stmt q(db_, std::string("SELECT ") + kFileCols + " FROM rec_files" + (state ? " WHERE state=?" : "") +
                  " ORDER BY id");
  if (state) q.bind(1, *state);
  std::vector<FileRow> out;
  while (q.step()) out.push_back(readFile(q));
  return out;
}

std::optional<FileRow> RecIndex::fileById(int64_t id) {
  std::lock_guard lk(mu_);
  Stmt q(db_, std::string("SELECT ") + kFileCols + " FROM rec_files WHERE id=?");
  q.bind(1, id);
  if (!q.step()) return std::nullopt;
  return readFile(q);
}

void RecIndex::deleteFile(int64_t id) {
  std::lock_guard lk(mu_);
  Tx tx(db_);
  Stmt q(db_, "SELECT camera_id,stream,MIN(start_us),MAX(end_us) FROM segments WHERE file_id=? GROUP BY camera_id,stream");
  q.bind(1, id);
  struct Range {
    std::string cam;
    int stream;
    int64_t from, to;
  };
  std::vector<Range> ranges;
  while (q.step()) ranges.push_back(Range{q.text(0), q.i32(1), q.i64(2), q.i64(3)});
  Stmt(db_, "DELETE FROM segments WHERE file_id=?").bind(1, id).run();
  for (const auto& r : ranges) {
    // 지운 세그먼트에 걸친 spans 를 통째로 지우고 그 구간의 남은 세그먼트로 다시 만든다.
    Stmt ext(db_, "SELECT MIN(start_us),MAX(end_us) FROM spans WHERE camera_id=? AND stream=? AND start_us<=? AND end_us>=?");
    ext.bind(1, r.cam).bind(2, r.stream).bind(3, r.to).bind(4, r.from);
    if (!ext.step() || ext.isNull(0)) continue;
    const int64_t s = ext.i64(0), e = ext.i64(1);
    Stmt(db_, "DELETE FROM spans WHERE camera_id=? AND stream=? AND start_us<=? AND end_us>=?")
        .bind(1, r.cam)
        .bind(2, r.stream)
        .bind(3, r.to)
        .bind(4, r.from)
        .run();
    rebuildSpans(db_, r.cam, r.stream, s, e);
  }
  Stmt(db_, "DELETE FROM rec_files WHERE id=?").bind(1, id).run();
  tx.commit();
}

// ---------------------------------------------------------------- segments · spans

void RecIndex::addSegment(const SegmentRow& row) {
  std::lock_guard lk(mu_);
  Tx tx(db_);
  Stmt(db_,
       "INSERT INTO segments(camera_id,stream,file_id,seg_no,start_us,end_us,\"offset\",length,frames,kind,has_event,"
       "keyframes) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)")
      .bind(1, row.camera_id)
      .bind(2, row.stream)
      .bind(3, row.file_id)
      .bind(4, row.seg_no)
      .bind(5, row.start_us)
      .bind(6, row.end_us)
      .bind(7, row.offset)
      .bind(8, row.length)
      .bind(9, row.frames)
      .bind(10, row.kind)
      .bind(11, row.has_event)
      .bindBlob(12, encodeKeyframes(row.keyframes))
      .run();

  // 바로 앞 span 이 같은 kind 이고 간격 < 2초면 늘리고, 아니면 새로 만든다.
  int64_t span_start = row.start_us, span_end = row.end_us;
  Stmt prev(db_,
            "SELECT start_us,end_us,kind FROM spans WHERE camera_id=? AND stream=? AND start_us<=? "
            "ORDER BY start_us DESC LIMIT 1");
  prev.bind(1, row.camera_id).bind(2, row.stream).bind(3, row.start_us);
  if (prev.step() && prev.i32(2) == row.kind && row.start_us - prev.i64(1) < kSpanGapUs) {
    span_start = prev.i64(0);
    span_end = std::max(prev.i64(1), row.end_us);
  }
  // 늦게 들어온(복구 등) 세그먼트가 뒤 span 과도 이어지면 합친다.
  for (;;) {
    Stmt next(db_,
              "SELECT start_us,end_us,kind FROM spans WHERE camera_id=? AND stream=? AND start_us>? "
              "ORDER BY start_us LIMIT 1");
    next.bind(1, row.camera_id).bind(2, row.stream).bind(3, span_start);
    if (!next.step() || next.i32(2) != row.kind || next.i64(0) - span_end >= kSpanGapUs) break;
    span_end = std::max(span_end, next.i64(1));
    Stmt(db_, "DELETE FROM spans WHERE camera_id=? AND stream=? AND start_us=?")
        .bind(1, row.camera_id)
        .bind(2, row.stream)
        .bind(3, next.i64(0))
        .run();
  }
  Stmt(db_,
       "INSERT INTO spans(camera_id,stream,start_us,end_us,kind) VALUES(?,?,?,?,?) "
       "ON CONFLICT(camera_id,stream,start_us) DO UPDATE SET end_us=MAX(end_us,excluded.end_us)")
      .bind(1, row.camera_id)
      .bind(2, row.stream)
      .bind(3, span_start)
      .bind(4, span_end)
      .bind(5, row.kind)
      .run();
  tx.commit();
}

std::vector<SegmentRow> RecIndex::segments(const std::string& camera_id, int stream, int64_t from_us, int64_t to_us) {
  std::lock_guard lk(mu_);
  Stmt q(db_, std::string("SELECT ") + kSegCols +
                  " FROM segments WHERE camera_id=? AND stream=? AND start_us<=? AND end_us>=? ORDER BY start_us");
  q.bind(1, camera_id).bind(2, stream).bind(3, to_us).bind(4, from_us);
  std::vector<SegmentRow> out;
  while (q.step()) out.push_back(readSegment(q));
  return out;
}

std::optional<SegmentRow> RecIndex::segmentAtOrBefore(const std::string& camera_id, int stream, int64_t ts_us) {
  std::lock_guard lk(mu_);
  Stmt q(db_, std::string("SELECT ") + kSegCols +
                  " FROM segments WHERE camera_id=? AND stream=? AND start_us<=? ORDER BY start_us DESC LIMIT 1");
  q.bind(1, camera_id).bind(2, stream).bind(3, ts_us);
  if (!q.step()) return std::nullopt;
  return readSegment(q);
}

std::optional<SegmentRow> RecIndex::nextSegment(const std::string& camera_id, int stream, int64_t after_start_us) {
  std::lock_guard lk(mu_);
  Stmt q(db_, std::string("SELECT ") + kSegCols +
                  " FROM segments WHERE camera_id=? AND stream=? AND start_us>? ORDER BY start_us LIMIT 1");
  q.bind(1, camera_id).bind(2, stream).bind(3, after_start_us);
  if (!q.step()) return std::nullopt;
  return readSegment(q);
}

std::optional<SegmentRow> RecIndex::prevSegment(const std::string& camera_id, int stream, int64_t before_start_us) {
  std::lock_guard lk(mu_);
  Stmt q(db_, std::string("SELECT ") + kSegCols +
                  " FROM segments WHERE camera_id=? AND stream=? AND start_us<? ORDER BY start_us DESC LIMIT 1");
  q.bind(1, camera_id).bind(2, stream).bind(3, before_start_us);
  if (!q.step()) return std::nullopt;
  return readSegment(q);
}

std::vector<SpanRow> RecIndex::spans(const std::string& camera_id, int stream, int64_t from_us, int64_t to_us) {
  std::lock_guard lk(mu_);
  Stmt q(db_,
         "SELECT camera_id,stream,start_us,end_us,kind FROM spans WHERE camera_id=? AND stream=? AND start_us<=? "
         "AND end_us>=? ORDER BY start_us");
  q.bind(1, camera_id).bind(2, stream).bind(3, to_us).bind(4, from_us);
  std::vector<SpanRow> out;
  while (q.step()) out.push_back(SpanRow{q.text(0), q.i32(1), q.i64(2), q.i64(3), q.i32(4)});
  return out;
}

// ---------------------------------------------------------------- events

void RecIndex::insertEvent(const nvr::dto::Event& ev) {
  std::lock_guard lk(mu_);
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

std::pair<std::vector<nvr::dto::Event>, std::string> RecIndex::searchEvents(const EventQuery& q) {
  using Param = std::variant<int64_t, std::string>;
  std::vector<Param> params{q.from_us, q.to_us};
  std::string sql = std::string("SELECT ") + kEventCols + " FROM events WHERE start_us>=? AND start_us<?";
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
  if (!q.cursor.empty()) {
    // 커서 = "<start_us>:<id>" — 앞 쪽 마지막 행의 정렬 키
    const size_t colon = q.cursor.find(':');
    int64_t cs = 0;
    if (colon == std::string::npos ||
        std::from_chars(q.cursor.data(), q.cursor.data() + colon, cs).ptr != q.cursor.data() + colon)
      throw std::invalid_argument("recindex: 잘못된 커서");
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
  for (size_t i = 0; i < params.size(); ++i) {
    std::visit([&](const auto& v) { s.bind(static_cast<int>(i + 1), v); }, params[i]);
  }
  std::vector<nvr::dto::Event> out;
  while (s.step()) out.push_back(readEvent(s));
  std::string next;
  if (out.size() > static_cast<size_t>(limit)) {
    out.resize(static_cast<size_t>(limit));
    next = std::to_string(out.back().start_us) + ":" + out.back().id;
  }
  return {std::move(out), std::move(next)};
}

bool RecIndex::ackEvent(const std::string& id, const std::string& user, int64_t ts_us) {
  std::lock_guard lk(mu_);
  Stmt(db_, "UPDATE events SET acked_by=?, acked_us=? WHERE id=?").bind(1, user).bind(2, ts_us).bind(3, id).run();
  return sqlite3_changes(db_) > 0;
}

std::vector<std::tuple<int64_t, std::string, std::string, int>> RecIndex::eventMarks(const std::string& camera_id,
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

std::map<std::string, std::pair<bool, int>> RecIndex::calendar(const std::string& camera_id, int year, int month,
                                                               int tz_offset_min) {
  using namespace std::chrono;
  const year_month ym{std::chrono::year{year}, std::chrono::month{static_cast<unsigned>(month)}};
  if (!ym.ok()) throw std::invalid_argument("recindex: 잘못된 연월");
  const unsigned last_day = static_cast<unsigned>(year_month_day_last{ym / last}.day());
  const int64_t offset_us = int64_t{tz_offset_min} * 60'000'000;

  std::lock_guard lk(mu_);
  std::map<std::string, std::pair<bool, int>> out;
  for (unsigned d = 1; d <= last_day; ++d) {
    // 현지 날짜의 0시 = 그 날짜의 UTC 0시 − 오프셋
    const int64_t ds = duration_cast<microseconds>(sys_days{ym / std::chrono::day{d}}.time_since_epoch()).count() -
                       offset_us;
    const int64_t de = ds + kDayUs;
    Stmt r(db_, "SELECT EXISTS(SELECT 1 FROM spans WHERE camera_id=? AND start_us<? AND end_us>?)");
    r.bind(1, camera_id).bind(2, de).bind(3, ds);
    r.step();
    Stmt e(db_, "SELECT COUNT(*) FROM events WHERE camera_id=? AND start_us>=? AND start_us<?");
    e.bind(1, camera_id).bind(2, ds).bind(3, de);
    e.step();
    char key[16];
    std::snprintf(key, sizeof key, "%04d-%02d-%02u", year, month, d);
    out[key] = {r.i32(0) != 0, e.i32(0)};
  }
  return out;
}

}  // namespace nvr::store
