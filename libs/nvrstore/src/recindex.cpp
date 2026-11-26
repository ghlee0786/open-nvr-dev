#include "nvrstore/recindex.h"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <set>
#include <stdexcept>
#include <system_error>

#include "nvrcore/time.h"
#include "nvrstore/file_id_allocator.h"
#include "nvrstore/recovery.h"

namespace nvr::store {

namespace fs = std::filesystem;

namespace {

constexpr int64_t kSpanGapUs = 2'000'000;  // 이어진 세그먼트로 보는 간격 상한(미만)
constexpr int64_t kDayUs = 86'400'000'000;
constexpr int kDeleteBatch = 5000;  // 파일 삭제 한 트랜잭션의 세그먼트 행 수
constexpr const char* kSchemaVersion = "2";

// 스키마 v2. 다시 열 때를 위해 IF NOT EXISTS 만 더했다. keys · bookmarks 는 옛 호출부가 옮겨 갈 때까지 남긴 표다.
constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS meta      (k TEXT PRIMARY KEY, v TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS volumes   (id INTEGER PRIMARY KEY, path TEXT UNIQUE NOT NULL,
                        role TEXT NOT NULL CHECK(role IN('record','event','spare')),
                        max_use_pct INTEGER DEFAULT 95, reserve_gb INTEGER DEFAULT 20,
                        state TEXT NOT NULL DEFAULT 'active' CHECK(state IN('active','draining','drained','offline','failed')),
                        state_us INTEGER);
CREATE TABLE IF NOT EXISTS rec_files (id INTEGER PRIMARY KEY, camera_id TEXT NOT NULL, stream INTEGER NOT NULL,
                        volume_id INTEGER NOT NULL REFERENCES volumes(id), path TEXT NOT NULL, key_id INTEGER NOT NULL,
                        day TEXT NOT NULL, start_us INTEGER NOT NULL, end_us INTEGER NOT NULL, size INTEGER NOT NULL,
                        last_seq INTEGER,
                        state TEXT NOT NULL CHECK(state IN('open','closed','recovered','damaged','deleting')),
                        locked INTEGER NOT NULL DEFAULT 0);
CREATE INDEX IF NOT EXISTS rf_cam_time ON rec_files(camera_id, stream, start_us);
CREATE INDEX IF NOT EXISTS rf_key      ON rec_files(key_id);
CREATE INDEX IF NOT EXISTS rf_vol_time ON rec_files(volume_id, start_us);
CREATE TABLE IF NOT EXISTS segments  (id INTEGER PRIMARY KEY, camera_id TEXT NOT NULL, stream INTEGER NOT NULL,
                        file_id INTEGER NOT NULL REFERENCES rec_files(id), seg_no INTEGER NOT NULL,
                        start_us INTEGER NOT NULL, end_us INTEGER NOT NULL,
                        "offset" INTEGER NOT NULL, length INTEGER NOT NULL, frames INTEGER NOT NULL,
                        kind INTEGER NOT NULL, has_event INTEGER NOT NULL DEFAULT 0,
                        time_flags INTEGER NOT NULL DEFAULT 0, keyframes BLOB);
CREATE INDEX IF NOT EXISTS seg_cam_time ON segments(camera_id, stream, start_us);
CREATE INDEX IF NOT EXISTS seg_file     ON segments(file_id);
CREATE TABLE IF NOT EXISTS spans     (camera_id TEXT, stream INTEGER, start_us INTEGER, end_us INTEGER, kind INTEGER,
                        PRIMARY KEY(camera_id, stream, start_us));
CREATE TABLE IF NOT EXISTS keys      (id INTEGER PRIMARY KEY, camera_id TEXT, day TEXT, suite INTEGER, wrapped BLOB, kek_id TEXT, created_us INTEGER, UNIQUE(camera_id, day));
CREATE TABLE IF NOT EXISTS bookmarks (id TEXT PRIMARY KEY, camera_id TEXT, start_us INTEGER, end_us INTEGER, title TEXT, note TEXT, created_by TEXT, locked INTEGER);
INSERT OR IGNORE INTO meta(k,v) VALUES('schema_version','2');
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
      bindText(i, v);
    }
    return *this;
  }
  // NOT NULL 열 — "" 도 빈 문자열로 넣는다.
  Stmt& bindText(int i, const std::string& v) {
    sqlite3_bind_text(s_, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
    return *this;
  }
  Stmt& bindBlob(int i, const std::vector<uint8_t>& v) {
    sqlite3_bind_blob(s_, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
    return *this;
  }
  Stmt& bind(int i, const std::optional<int64_t>& v) {
    if (v) return bind(i, *v);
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

std::string utf8(const fs::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

fs::path fromUtf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

fs::path eventsPathOf(const fs::path& recindex) { return recindex.parent_path() / "events.db"; }

sqlite3* openConn(const fs::path& path, bool create) {
  sqlite3* db = nullptr;
  const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX | (create ? SQLITE_OPEN_CREATE : 0);
  if (sqlite3_open_v2(utf8(path).c_str(), &db, flags, nullptr) != SQLITE_OK) {
    const std::string msg = std::string("recindex: 열기 실패 — ") + (db ? sqlite3_errmsg(db) : "?");
    sqlite3_close_v2(db);
    throw std::runtime_error(msg);
  }
  sqlite3_busy_timeout(db, 5000);
  return db;
}

// 옛 판의 events 표를 events.db 로 옮긴다(이벤트는 .nvb 에서 되살릴 수 없다). 실패하면 예외 — 옛 DB 를 옮기지 않는다.
void migrateEvents(sqlite3* old_db, const fs::path& events_db) {
  EventIndex::open(events_db);  // 스키마를 만든다
  Stmt(old_db, "ATTACH DATABASE ? AS ev").bindText(1, utf8(events_db)).run();
  try {
    exec(old_db,
         "INSERT OR IGNORE INTO ev.events(id,camera_id,type,severity,start_us,end_us,source,data,snapshot_path,clip_path,"
         "acked_by,acked_us) SELECT id,camera_id,type,severity,start_us,end_us,source,data,snapshot_path,clip_path,"
         "acked_by,acked_us FROM main.events");
  } catch (...) {
    sqlite3_exec(old_db, "DETACH DATABASE ev", nullptr, nullptr, nullptr);
    throw;
  }
  exec(old_db, "DETACH DATABASE ev");
}

// 그대로 써도 되면 "", 아니면 옮겨 둘 까닭. 빈 DB(표 없음)는 그대로 쓴다.
std::string inspect(const fs::path& path) {
  sqlite3* db = nullptr;
  try {
    db = openConn(path, false);
  } catch (const std::exception&) {
    return "열 수 없음";
  }
  std::string why;
  bool old_events = false;
  try {
    Stmt qc(db, "PRAGMA quick_check");
    if (!qc.step() || qc.text(0) != "ok") why = "quick_check 실패";
    if (why.empty()) {
      Stmt t(db, "SELECT name FROM sqlite_master WHERE type='table'");
      std::set<std::string> tables;
      while (t.step()) tables.insert(t.text(0));
      if (tables.count("meta")) {
        Stmt v(db, "SELECT v FROM meta WHERE k='schema_version'");
        if (!v.step() || v.text(0) != kSchemaVersion) why = "스키마 판이 다름";
      } else if (!tables.empty()) {
        why = "스키마 판이 다름";
        old_events = tables.count("events") > 0;
      }
    }
  } catch (const std::runtime_error&) {
    why = "quick_check 실패";  // 깨진 파일은 prepare · step 에서 SQLITE_CORRUPT · NOTADB 로 나온다
  }
  try {
    if (old_events) migrateEvents(db, eventsPathOf(path));
  } catch (...) {
    sqlite3_close_v2(db);
    throw;
  }
  sqlite3_close_v2(db);
  return why;
}

// recindex.db → recindex.db.bad-<UTC 시각>(-wal 도 같이). -shm 은 다시 만들어지므로 지운다.
fs::path moveAside(const fs::path& path) {
  using namespace std::chrono;
  const sys_time<microseconds> now{microseconds{nvr::nowUs()}};
  const auto day = floor<days>(now);
  const year_month_day ymd{day};
  const hh_mm_ss hms{floor<seconds>(now - day)};
  char stamp[32];
  std::snprintf(stamp, sizeof stamp, "%04d%02u%02uT%02d%02d%02dZ", static_cast<int>(ymd.year()),
                static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()), static_cast<int>(hms.hours().count()),
                static_cast<int>(hms.minutes().count()), static_cast<int>(hms.seconds().count()));
  fs::path bad = path;
  bad += std::string(".bad-") + stamp;
  for (int n = 2; fs::exists(bad); ++n) {
    bad = path;
    bad += std::string(".bad-") + stamp + "-" + std::to_string(n);
  }
  fs::rename(path, bad);
  std::error_code ec;
  fs::path wal = path, bad_wal = bad, shm = path;
  wal += "-wal";
  bad_wal += "-wal";
  shm += "-shm";
  if (fs::exists(wal, ec)) fs::rename(wal, bad_wal, ec);
  fs::remove(shm, ec);
  return bad;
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

constexpr const char* kFileCols =
    "id,camera_id,stream,volume_id,path,key_id,day,start_us,end_us,size,last_seq,state,locked";
FileRow readFile(Stmt& s) {
  FileRow f;
  f.id = s.i64(0);
  f.camera_id = s.text(1);
  f.stream = s.i32(2);
  f.volume_id = s.i64(3);
  f.path = s.text(4);
  f.key_id = s.i64(5);
  f.day = s.text(6);
  f.start_us = s.i64(7);
  f.end_us = s.i64(8);
  f.size = s.i64(9);
  if (!s.isNull(10)) f.last_seq = s.i64(10);
  f.state = s.text(11);
  f.locked = s.i32(12);
  return f;
}

constexpr const char* kSegCols =
    "id,camera_id,stream,file_id,seg_no,start_us,end_us,\"offset\",length,frames,kind,has_event,keyframes,time_flags";
SegmentRow readSegment(Stmt& s) {
  return SegmentRow{s.i64(0), s.text(1), s.i32(2),  s.i64(3),  s.i64(4),  s.i64(5),
                    s.i64(6), s.i64(7),  s.i64(8),  s.i64(9),  s.i32(10), s.i32(11),
                    decodeKeyframes(s.blob(12)), s.i32(13)};
}

constexpr const char* kVolCols = "id,path,role,max_use_pct,reserve_gb,state,state_us";
VolumeRow readVolume(Stmt& s) {
  VolumeRow v;
  v.id = s.i64(0);
  v.path = s.text(1);
  v.role = s.text(2);
  v.max_use_pct = s.isNull(3) ? 95 : s.i32(3);
  v.reserve_gb = s.isNull(4) ? 20 : s.i32(4);
  v.state = s.text(5);
  v.state_us = s.i64(6);
  return v;
}

// 세그먼트 행을 넣고 spans 를 고친다(호출자의 트랜잭션 안에서). 바로 앞 span 이 같은 kind 이고 간격 < 2초면 늘리고,
// 늦게 들어온(복구 · 재구축) 세그먼트가 뒤 span 과도 이어지면 합친다.
void insertSegment(sqlite3* db, const SegmentRow& row) {
  Stmt(db,
       "INSERT INTO segments(camera_id,stream,file_id,seg_no,start_us,end_us,\"offset\",length,frames,kind,has_event,"
       "keyframes,time_flags) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)")
      .bindText(1, row.camera_id)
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
      .bind(13, row.time_flags)
      .run();

  int64_t span_start = row.start_us, span_end = row.end_us;
  Stmt prev(db,
            "SELECT start_us,end_us,kind FROM spans WHERE camera_id=? AND stream=? AND start_us<=? "
            "ORDER BY start_us DESC LIMIT 1");
  prev.bind(1, row.camera_id).bind(2, row.stream).bind(3, row.start_us);
  if (prev.step() && prev.i32(2) == row.kind && row.start_us - prev.i64(1) < kSpanGapUs) {
    span_start = prev.i64(0);
    span_end = std::max(prev.i64(1), row.end_us);
  }
  for (;;) {
    Stmt next(db,
              "SELECT start_us,end_us,kind FROM spans WHERE camera_id=? AND stream=? AND start_us>? "
              "ORDER BY start_us LIMIT 1");
    next.bind(1, row.camera_id).bind(2, row.stream).bind(3, span_start);
    if (!next.step() || next.i32(2) != row.kind || next.i64(0) - span_end >= kSpanGapUs) break;
    span_end = std::max(span_end, next.i64(1));
    Stmt(db, "DELETE FROM spans WHERE camera_id=? AND stream=? AND start_us=?")
        .bind(1, row.camera_id)
        .bind(2, row.stream)
        .bind(3, next.i64(0))
        .run();
  }
  Stmt(db,
       "INSERT INTO spans(camera_id,stream,start_us,end_us,kind) VALUES(?,?,?,?,?) "
       "ON CONFLICT(camera_id,stream,start_us) DO UPDATE SET end_us=MAX(end_us,excluded.end_us)")
      .bind(1, row.camera_id)
      .bind(2, row.stream)
      .bind(3, span_start)
      .bind(4, span_end)
      .bind(5, row.kind)
      .run();
}

// 파일 file_id 의 세그먼트(카메라 · 스트림, [from, to])가 빠진 것처럼 spans 를 고친다. 걸친 span 을 통째로 다시 만들면
// 30일 이어진 span 이 수십만 행을 읽으므로, 앞 · 뒤 조각은 경계 세그먼트 하나씩만 보고 가운데만 남은 세그먼트로 다시 잇는다.
void repairSpans(sqlite3* db, const std::string& cam, int stream, int64_t file_id, int64_t from, int64_t to) {
  Stmt q(db,
         "SELECT start_us,end_us,kind FROM spans WHERE camera_id=? AND stream=? AND start_us<=? AND end_us>=? "
         "ORDER BY start_us");
  q.bind(1, cam).bind(2, stream).bind(3, to).bind(4, from);
  std::vector<SpanRow> hit;
  while (q.step()) hit.push_back(SpanRow{cam, stream, q.i64(0), q.i64(1), q.i32(2)});
  if (hit.empty()) return;

  std::vector<SpanRow> pieces;
  const SpanRow &lo = hit.front(), &hi = hit.back();
  if (lo.start_us < from) {
    // 앞 조각 = 그 span 의 앞부분(이어진 세그먼트의 앞부분도 이어져 있다). 끝은 from 앞에서 시작하는 마지막 세그먼트의 끝.
    Stmt h(db,
           "SELECT end_us FROM segments WHERE camera_id=? AND stream=? AND start_us>=? AND start_us<? AND file_id<>? "
           "ORDER BY start_us DESC LIMIT 1");
    h.bind(1, cam).bind(2, stream).bind(3, lo.start_us).bind(4, from).bind(5, file_id);
    if (h.step()) pieces.push_back(SpanRow{cam, stream, lo.start_us, h.i64(0), lo.kind});
  }
  Stmt m(db,
         "SELECT start_us,end_us,kind FROM segments WHERE camera_id=? AND stream=? AND start_us>=? AND start_us<=? "
         "AND file_id<>? ORDER BY start_us");
  m.bind(1, cam).bind(2, stream).bind(3, from).bind(4, to).bind(5, file_id);
  while (m.step()) pieces.push_back(SpanRow{cam, stream, m.i64(0), m.i64(1), m.i32(2)});
  if (hi.end_us > to) {
    Stmt t(db,
           "SELECT start_us FROM segments WHERE camera_id=? AND stream=? AND start_us>? AND start_us<=? AND file_id<>? "
           "ORDER BY start_us LIMIT 1");
    t.bind(1, cam).bind(2, stream).bind(3, to).bind(4, hi.end_us).bind(5, file_id);
    if (t.step()) pieces.push_back(SpanRow{cam, stream, t.i64(0), hi.end_us, hi.kind});
  }

  std::vector<SpanRow> out;
  for (const auto& p : pieces) {
    if (!out.empty() && out.back().kind == p.kind && p.start_us - out.back().end_us < kSpanGapUs) {
      out.back().end_us = std::max(out.back().end_us, p.end_us);
    } else {
      out.push_back(p);
    }
  }
  Stmt(db, "DELETE FROM spans WHERE camera_id=? AND stream=? AND start_us<=? AND end_us>=?")
      .bind(1, cam)
      .bind(2, stream)
      .bind(3, to)
      .bind(4, from)
      .run();
  for (const auto& sp : out) {
    Stmt(db,
         "INSERT INTO spans(camera_id,stream,start_us,end_us,kind) VALUES(?,?,?,?,?) "
         "ON CONFLICT(camera_id,stream,start_us) DO UPDATE SET end_us=MAX(end_us,excluded.end_us)")
        .bind(1, sp.camera_id)
        .bind(2, sp.stream)
        .bind(3, sp.start_us)
        .bind(4, sp.end_us)
        .bind(5, sp.kind)
        .run();
  }
}

int64_t highWater(sqlite3* db) {
  Stmt q(db,
         "SELECT MAX(IFNULL((SELECT CAST(v AS INTEGER) FROM meta WHERE k='file_id_hw'),0),"
         "IFNULL((SELECT MAX(id) FROM rec_files),0))");
  q.step();
  return q.i64(0);
}

void insertFile(sqlite3* db, const FileRow& row, int64_t id) {
  Stmt(db,
       "INSERT INTO rec_files(id,camera_id,stream,volume_id,path,key_id,day,start_us,end_us,size,last_seq,state,locked) "
       "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)")
      .bind(1, id)
      .bindText(2, row.camera_id)
      .bind(3, row.stream)
      .bind(4, row.volume_id)
      .bindText(5, row.path)
      .bind(6, row.key_id)
      .bindText(7, row.day.empty() ? nvr::dayOf(row.start_us) : row.day)
      .bind(8, row.start_us)
      .bind(9, row.end_us)
      .bind(10, row.size)
      .bind(11, row.last_seq)
      .bindText(12, row.state)
      .bind(13, row.locked)
      .run();
}

SegmentRow segmentRowOf(const FileRow& f, const SegmentSummary& s) {
  SegmentRow r;
  r.camera_id = f.camera_id;
  r.stream = f.stream;
  r.file_id = f.id;
  r.seg_no = s.seg_no;
  r.start_us = s.start_us;
  r.end_us = s.end_us;
  r.offset = static_cast<int64_t>(s.offset);
  r.length = static_cast<int64_t>(s.length);
  r.frames = s.frames;
  r.kind = s.kind;
  r.keyframes = s.keyframes;
  return r;
}

}  // namespace

// 읽기 연결 하나를 잡고 있는 동안의 잠금
class RecIndex::ReadLock {
 public:
  explicit ReadLock(Reader& r) : db_(r.db), lk_(r.mu) {}
  sqlite3* db() const { return db_; }

 private:
  sqlite3* db_;
  std::unique_lock<std::mutex> lk_;
};

RecIndex::ReadLock RecIndex::reader() { return ReadLock(readers_[next_reader_++ % readers_.size()]); }

std::unique_ptr<RecIndex> RecIndex::open(const fs::path& path) {
  if (path.has_parent_path()) fs::create_directories(path.parent_path());
  std::unique_ptr<RecIndex> idx(new RecIndex());
  idx->path_ = path;
  std::error_code ec;
  bool fresh = !fs::exists(path, ec) || fs::file_size(path, ec) == 0;
  if (fresh) {
    // DB 만 지워지고 남은 -wal · -shm 이 새 DB 에 섞이지 않게
    fs::path wal = path, shm = path;
    wal += "-wal";
    shm += "-shm";
    fs::remove(wal, ec);
    fs::remove(shm, ec);
  } else if (!inspect(path).empty()) {
    idx->moved_aside_ = moveAside(path);
    fresh = true;
  }
  idx->w_ = openConn(path, true);
  // WAL + synchronous=NORMAL: 캐시라 커밋마다 fsync 하지 않는다. 전원이 나가면 마지막 커밋 몇 개만 잃고 reconcile 이 다시 넣는다.
  exec(idx->w_, "PRAGMA journal_mode=WAL");
  exec(idx->w_, "PRAGMA synchronous=NORMAL");
  exec(idx->w_, "PRAGMA journal_size_limit=67108864");
  exec(idx->w_, kSchema);
  for (auto& r : idx->readers_) {
    r.db = openConn(path, false);
    exec(r.db, "PRAGMA query_only=1");
  }
  // 자동 체크포인트(wal_autocheckpoint=1000)는 그 문턱을 넘긴 커밋 안에서 DB 를 쓰고 fsync 해 녹화 커밋 · 삭제
  // 트랜잭션을 수백 ms 붙잡는다. 같은 문턱을 WAL 훅으로 보고 유지 스레드의 연결에서 대신 한다(훅이 자동 체크포인트를 대체한다).
  idx->ck_ = openConn(path, false);
  sqlite3_busy_timeout(idx->ck_, 0);  // TRUNCATE 는 쓰기 · 읽기를 기다리지 않고 한 번만 시도한다(실패하면 다음 차례)
  exec(idx->ck_, "PRAGMA journal_size_limit=67108864");
  sqlite3_wal_hook(
      idx->w_,
      [](void* self, sqlite3*, const char*, int pages) {
        if (pages >= 1000) static_cast<RecIndex*>(self)->requestCheckpoint();
        return SQLITE_OK;
      },
      idx.get());
  idx->needs_rebuild_ = fresh;
  idx->maint_ = std::thread([p = idx.get()] { p->maintain(); });
  return idx;
}

// 일반 쓰기는 기다리는 수를 알리고, 대량 삭제(bulk)는 기다리는 쓰기가 없을 때만 잡는다 — std::mutex 는 공정하지 않아
// 삭제가 트랜잭션 사이에 곧바로 다시 잡으면 녹화 커밋이 파일 삭제가 다 끝날 때까지 밀린다.
class RecIndex::WriteLock {
 public:
  explicit WriteLock(RecIndex& x, bool bulk = false) : x_(x) {
    if (bulk) {
      while (x_.waiting_.load() > 0) std::this_thread::yield();
    } else {
      ++x_.waiting_;
    }
    x_.mu_.lock();
    if (!bulk) --x_.waiting_;
  }
  ~WriteLock() {
    x_.last_write_us_ = nvr::monotonicUs();
    x_.mu_.unlock();
  }
  WriteLock(const WriteLock&) = delete;
  WriteLock& operator=(const WriteLock&) = delete;

 private:
  RecIndex& x_;
};

RecIndex::~RecIndex() {
  if (maint_.joinable()) {
    {
      std::lock_guard lk(maint_mu_);
      stop_ = true;
    }
    maint_cv_.notify_all();
    maint_.join();
  }
  events_.reset();
  for (auto& r : readers_) sqlite3_close_v2(r.db);
  sqlite3_close_v2(ck_);
  sqlite3_close_v2(w_);
}

void RecIndex::requestCheckpoint() {
  {
    std::lock_guard lk(maint_mu_);
    ckpt_ = true;
  }
  maint_cv_.notify_one();
}

void RecIndex::maintain() {
  using namespace std::chrono_literals;
  constexpr int64_t kTruncateEveryUs = 300'000'000, kIdleUs = 1'000'000;
  int64_t last_truncate = nvr::monotonicUs();
  std::unique_lock lk(maint_mu_);
  for (;;) {
    maint_cv_.wait_for(lk, 30s, [&] { return stop_ || ckpt_; });
    if (stop_) break;
    ckpt_ = false;
    lk.unlock();
    // 쓰기 잠금 밖이다 — WAL 에서는 체크포인트와 커밋이 함께 돈다.
    sqlite3_wal_checkpoint_v2(ck_, nullptr, SQLITE_CHECKPOINT_PASSIVE, nullptr, nullptr);
    const int64_t now = nvr::monotonicUs();
    if (now - last_truncate >= kTruncateEveryUs && now - last_write_us_.load() >= kIdleUs &&
        sqlite3_wal_checkpoint_v2(ck_, nullptr, SQLITE_CHECKPOINT_TRUNCATE, nullptr, nullptr) == SQLITE_OK)
      last_truncate = now;
    lk.lock();
    maint_cv_.wait_for(lk, 1s, [&] { return stop_; });  // 읽기가 WAL 을 붙잡아 문턱을 못 내려도 연달아 돌지 않게
  }
}

EventIndex& RecIndex::events() {
  std::lock_guard lk(events_mu_);
  if (!events_) events_ = EventIndex::open(eventsPathOf(path_));
  return *events_;
}

// ---------------------------------------------------------------- volumes

int64_t RecIndex::ensureVolume(const fs::path& path, const std::string& role) {
  WriteLock lk(*this);
  const std::string p = utf8(path);
  Stmt(w_, "INSERT OR IGNORE INTO volumes(path,role) VALUES(?,?)").bindText(1, p).bindText(2, role).run();
  Stmt q(w_, "SELECT id FROM volumes WHERE path=?");
  q.bindText(1, p);
  if (!q.step()) fail(w_, "볼륨 조회");
  return q.i64(0);
}

std::vector<VolumeRow> RecIndex::volumes() {
  auto r = reader();
  Stmt q(r.db(), std::string("SELECT ") + kVolCols + " FROM volumes ORDER BY id");
  std::vector<VolumeRow> out;
  while (q.step()) out.push_back(readVolume(q));
  return out;
}

void RecIndex::setVolumeState(int64_t id, const std::string& state, int64_t now_us) {
  WriteLock lk(*this);
  Stmt(w_, "UPDATE volumes SET state=?, state_us=? WHERE id=?").bindText(1, state).bind(2, now_us).bind(3, id).run();
}

bool RecIndex::setVolumeLimits(int64_t id, int max_use_pct, int reserve_gb) {
  WriteLock lk(*this);
  Stmt(w_, "UPDATE volumes SET max_use_pct=?, reserve_gb=? WHERE id=?")
      .bind(1, int64_t{max_use_pct})
      .bind(2, int64_t{reserve_gb})
      .bind(3, id)
      .run();
  return sqlite3_changes(w_) > 0;
}

bool RecIndex::isOnline(const std::string& s) { return s == "active" || s == "draining" || s == "drained"; }

// ---------------------------------------------------------------- keys(옛 표)

std::optional<KeyRow> RecIndex::keyFor(const std::string& camera_id, const std::string& day) {
  auto r = reader();
  Stmt q(r.db(), std::string("SELECT ") + kKeyCols + " FROM keys WHERE camera_id=? AND day=?");
  q.bind(1, camera_id).bind(2, day);
  if (!q.step()) return std::nullopt;
  return readKey(q);
}

std::optional<KeyRow> RecIndex::keyById(int64_t id) {
  auto r = reader();
  Stmt q(r.db(), std::string("SELECT ") + kKeyCols + " FROM keys WHERE id=?");
  q.bind(1, id);
  if (!q.step()) return std::nullopt;
  return readKey(q);
}

int64_t RecIndex::insertKey(const KeyRow& row) {
  WriteLock lk(*this);
  Stmt(w_, "INSERT INTO keys(camera_id,day,suite,wrapped,kek_id,created_us) VALUES(?,?,?,?,?,?)")
      .bind(1, row.camera_id)
      .bind(2, row.day)
      .bind(3, row.suite)
      .bindBlob(4, row.wrapped)
      .bind(5, row.kek_id)
      .bind(6, row.created_us)
      .run();
  return sqlite3_last_insert_rowid(w_);
}

void RecIndex::deleteKey(int64_t id) {
  WriteLock lk(*this);
  Stmt(w_, "DELETE FROM keys WHERE id=?").bind(1, id).run();
}

// ---------------------------------------------------------------- rec_files

int64_t RecIndex::createFile(const FileRow& row) {
  WriteLock lk(*this);
  Tx tx(w_);
  // file_id 는 지운 뒤에도 다시 쓰면 안 된다. 가장 큰 행을 지워도 고수위가 남도록 meta.file_id_hw 에 적는다.
  const int64_t hw = highWater(w_);
  const int64_t id = row.id > 0 ? row.id : hw + 1;
  insertFile(w_, row, id);
  Stmt(w_, "INSERT OR REPLACE INTO meta(k,v) VALUES('file_id_hw',?)").bindText(1, std::to_string(std::max(hw, id))).run();
  tx.commit();
  return id;
}

void RecIndex::updateFile(int64_t id, int64_t end_us, int64_t size, const std::string& state,
                          std::optional<int64_t> last_seq) {
  WriteLock lk(*this);
  Stmt(w_, "UPDATE rec_files SET end_us=?, size=?, state=?, last_seq=IFNULL(?, last_seq) WHERE id=?")
      .bind(1, end_us)
      .bind(2, size)
      .bindText(3, state)
      .bind(4, last_seq)
      .bind(5, id)
      .run();
}

std::vector<FileRow> RecIndex::files(std::optional<std::string> state) {
  auto r = reader();
  Stmt q(r.db(), std::string("SELECT ") + kFileCols + " FROM rec_files" + (state ? " WHERE state=?" : "") +
                     " ORDER BY id");
  if (state) q.bindText(1, *state);
  std::vector<FileRow> out;
  while (q.step()) out.push_back(readFile(q));
  return out;
}

std::optional<FileRow> RecIndex::fileById(int64_t id) {
  auto r = reader();
  Stmt q(r.db(), std::string("SELECT ") + kFileCols + " FROM rec_files WHERE id=?");
  q.bind(1, id);
  if (!q.step()) return std::nullopt;
  return readFile(q);
}

void RecIndex::markDeleting(int64_t id) {
  WriteLock lk(*this);
  Stmt(w_, "UPDATE rec_files SET state='deleting' WHERE id=?").bind(1, id).run();
}

void RecIndex::deleteFile(int64_t id) {
  removeSegments(id, true);
  WriteLock lk(*this, true);
  Stmt(w_, "DELETE FROM rec_files WHERE id=?").bind(1, id).run();
}

void RecIndex::dropSegments(int64_t id) { removeSegments(id, false); }

void RecIndex::removeSegments(int64_t id, bool mark_deleting) {
  {
    WriteLock lk(*this, true);
    Tx tx(w_);
    if (mark_deleting) Stmt(w_, "UPDATE rec_files SET state='deleting' WHERE id=?").bind(1, id).run();
    // spans 를 먼저 고친다 — 세그먼트를 지우는 도중에 죽어도 spans 는 남은 세그먼트와 맞는다.
    Stmt q(w_, "SELECT camera_id,stream,MIN(start_us),MAX(end_us) FROM segments WHERE file_id=? GROUP BY camera_id,stream");
    q.bind(1, id);
    while (q.step()) repairSpans(w_, q.text(0), q.i32(1), id, q.i64(2), q.i64(3));
    tx.commit();
  }
  // 한 트랜잭션을 짧게 — 트랜잭션 사이마다 기다리는 녹화 커밋이 먼저 쓰기 잠금을 잡는다.
  for (;;) {
    WriteLock lk(*this, true);
    Stmt(w_, "DELETE FROM segments WHERE id IN (SELECT id FROM segments WHERE file_id=? LIMIT ?)")
        .bind(1, id)
        .bind(2, int64_t{kDeleteBatch})
        .run();
    const int n = sqlite3_changes(w_);
    if (n < kDeleteBatch) break;
  }
}

int64_t RecIndex::fileIdHighWater() {
  WriteLock lk(*this);
  return highWater(w_);
}

// ---------------------------------------------------------------- segments · spans

void RecIndex::addSegment(const SegmentRow& row) {
  WriteLock lk(*this);
  Tx tx(w_);
  insertSegment(w_, row);
  tx.commit();
}

std::vector<SegmentRow> RecIndex::segments(const std::string& camera_id, int stream, int64_t from_us, int64_t to_us) {
  auto r = reader();
  Stmt q(r.db(), std::string("SELECT ") + kSegCols +
                     " FROM segments WHERE camera_id=? AND stream=? AND start_us<=? AND end_us>=? ORDER BY start_us");
  q.bind(1, camera_id).bind(2, stream).bind(3, to_us).bind(4, from_us);
  std::vector<SegmentRow> out;
  while (q.step()) out.push_back(readSegment(q));
  return out;
}

std::vector<SegmentRow> RecIndex::segmentsOfFile(int64_t file_id) {
  auto r = reader();
  Stmt q(r.db(), std::string("SELECT ") + kSegCols + " FROM segments WHERE file_id=? ORDER BY start_us");
  q.bind(1, file_id);
  std::vector<SegmentRow> out;
  while (q.step()) out.push_back(readSegment(q));
  return out;
}

std::optional<SegmentRow> RecIndex::segmentAtOrBefore(const std::string& camera_id, int stream, int64_t ts_us) {
  auto r = reader();
  Stmt q(r.db(), std::string("SELECT ") + kSegCols +
                     " FROM segments WHERE camera_id=? AND stream=? AND start_us<=? ORDER BY start_us DESC LIMIT 1");
  q.bind(1, camera_id).bind(2, stream).bind(3, ts_us);
  if (!q.step()) return std::nullopt;
  return readSegment(q);
}

std::optional<SegmentRow> RecIndex::nextSegment(const std::string& camera_id, int stream, int64_t after_start_us) {
  auto r = reader();
  Stmt q(r.db(), std::string("SELECT ") + kSegCols +
                     " FROM segments WHERE camera_id=? AND stream=? AND start_us>? ORDER BY start_us LIMIT 1");
  q.bind(1, camera_id).bind(2, stream).bind(3, after_start_us);
  if (!q.step()) return std::nullopt;
  return readSegment(q);
}

std::optional<SegmentRow> RecIndex::prevSegment(const std::string& camera_id, int stream, int64_t before_start_us) {
  auto r = reader();
  Stmt q(r.db(), std::string("SELECT ") + kSegCols +
                     " FROM segments WHERE camera_id=? AND stream=? AND start_us<? ORDER BY start_us DESC LIMIT 1");
  q.bind(1, camera_id).bind(2, stream).bind(3, before_start_us);
  if (!q.step()) return std::nullopt;
  return readSegment(q);
}

std::vector<SpanRow> RecIndex::spans(const std::string& camera_id, int stream, int64_t from_us, int64_t to_us) {
  auto r = reader();
  Stmt q(r.db(),
         "SELECT camera_id,stream,start_us,end_us,kind FROM spans WHERE camera_id=? AND stream=? AND start_us<=? "
         "AND end_us>=? ORDER BY start_us");
  q.bind(1, camera_id).bind(2, stream).bind(3, to_us).bind(4, from_us);
  std::vector<SpanRow> out;
  while (q.step()) out.push_back(SpanRow{q.text(0), q.i32(1), q.i64(2), q.i64(3), q.i32(4)});
  return out;
}

std::map<std::string, bool> RecIndex::calendar(const std::string& camera_id, int year, int month, int tz_offset_min) {
  using namespace std::chrono;
  const year_month ym{std::chrono::year{year}, std::chrono::month{static_cast<unsigned>(month)}};
  if (!ym.ok()) throw std::invalid_argument("recindex: 잘못된 연월");
  const unsigned last_day = static_cast<unsigned>(year_month_day_last{ym / last}.day());
  const int64_t offset_us = int64_t{tz_offset_min} * 60'000'000;

  auto r = reader();
  std::map<std::string, bool> out;
  for (unsigned d = 1; d <= last_day; ++d) {
    // 현지 날짜의 0시 = 그 날짜의 UTC 0시 − 오프셋
    const int64_t ds = duration_cast<microseconds>(sys_days{ym / std::chrono::day{d}}.time_since_epoch()).count() -
                       offset_us;
    Stmt q(r.db(), "SELECT EXISTS(SELECT 1 FROM spans WHERE camera_id=? AND start_us<? AND end_us>?)");
    q.bind(1, camera_id).bind(2, ds + kDayUs).bind(3, ds);
    q.step();
    char key[16];
    std::snprintf(key, sizeof key, "%04d-%02d-%02u", year, month, d);
    out[key] = q.i32(0) != 0;
  }
  return out;
}

// ---------------------------------------------------------------- rebuild · reconcile

void RecIndex::indexFile(int64_t volume_id, const fs::path& path, const FileHeaderInfo& hdr,
                         const KeyResolver& resolver, ScanStats& stats) {
  std::error_code ec;
  FileRow row;
  row.id = static_cast<int64_t>(hdr.file_id);
  row.camera_id = hdr.camera.str();
  row.stream = hdr.stream;
  row.volume_id = volume_id;
  row.path = utf8(path);
  row.key_id = static_cast<int64_t>(hdr.key_id);
  char day[16];
  std::snprintf(day, sizeof day, "%08u", static_cast<unsigned>(hdr.key_day));
  row.day = day;
  row.start_us = row.end_us = hdr.created_us;
  row.size = static_cast<int64_t>(fs::file_size(path, ec));
  row.state = "damaged";
  std::vector<SegmentSummary> segs;
  try {
    auto reader = BlockReader::open(path, resolver);
    if (auto fe = reader->readFileEnd()) {
      segs = std::move(fe->segments);
      row.state = fe->recovered ? "recovered" : "closed";
      row.last_seq = fe->last_seq;
    } else {
      reader.reset();  // recoverFile 이 같은 파일을 자른다(Windows 는 열린 핸들이 있으면 못 자른다)
      auto r = recoverFile(path, resolver);
      segs = std::move(r.segments);
      row.size = static_cast<int64_t>(r.valid_end);
      row.last_seq = r.last_seq;
      row.state = r.auth_failed > 0 || r.seq_gaps > 0 ? "damaged" : "recovered";
      if (row.state == "recovered") ++stats.recovered;
      stats.files.push_back({row.id, row.camera_id, row.state, r.truncated_bytes, r.auth_failed});
    }
  } catch (const KeyMissing&) {
    ++stats.key_missing;
  } catch (const std::exception&) {
    // 헤더 태그 실패 · 읽기 오류 — damaged 로 두고 파일은 건드리지 않는다
  }
  for (const auto& s : segs) {
    row.start_us = std::min(row.start_us, s.start_us);
    row.end_us = std::max(row.end_us, s.end_us);
  }
  if (row.state == "damaged") ++stats.damaged;

  WriteLock lk(*this);
  Tx tx(w_);
  insertFile(w_, row, row.id);
  for (const auto& s : segs) insertSegment(w_, segmentRowOf(row, s));
  tx.commit();
  ++stats.indexed;
}

void RecIndex::indexOrphans(const KeyResolver& resolver, ScanStats& stats) {
  std::set<int64_t> known;
  {
    auto r = reader();
    Stmt q(r.db(), "SELECT id FROM rec_files");
    while (q.step()) known.insert(q.i64(0));
  }
  for (const auto& v : volumes()) {
    if (!isOnline(v.state)) continue;
    for (const auto& [id, path] : listRecFiles(fromUtf8(v.path))) {
      if (known.count(static_cast<int64_t>(id))) continue;
      const auto hdr = BlockReader::peekHeader(path);
      if (!hdr) {
        ++stats.damaged;  // v2 헤더가 아니면 카메라 · 키를 몰라 행을 만들 수 없다(파일은 그대로 둔다)
        continue;
      }
      // 행 id 는 헤더의 file_id 다(계약상 이름과 같다). 이름만 바꿔 옮겨 온 파일이 있는 행과 겹치면 건너뛴다.
      if (!known.insert(static_cast<int64_t>(hdr->file_id)).second) continue;
      indexFile(v.id, path, *hdr, resolver, stats);
    }
  }
}

ScanStats RecIndex::rebuild(const KeyResolver& resolver) {
  ScanStats stats;
  indexOrphans(resolver, stats);
  WriteLock lk(*this);
  const fs::path ev = eventsPathOf(path_);
  std::error_code ec;
  if (fs::exists(ev, ec)) {
    Stmt(w_, "ATTACH DATABASE ? AS ev").bindText(1, utf8(ev)).run();
    try {
      exec(w_,
           "UPDATE segments SET has_event=EXISTS(SELECT 1 FROM ev.events e WHERE e.camera_id=segments.camera_id "
           "AND e.start_us>=segments.start_us AND e.start_us<segments.end_us)");
    } catch (...) {
      sqlite3_exec(w_, "DETACH DATABASE ev", nullptr, nullptr, nullptr);
      throw;
    }
    exec(w_, "DETACH DATABASE ev");
  }
  Stmt(w_, "INSERT OR REPLACE INTO meta(k,v) VALUES('rebuilt_us',?)").bindText(1, std::to_string(nvr::nowUs())).run();
  needs_rebuild_ = false;
  return stats;
}

ScanStats RecIndex::reconcile(const KeyResolver& resolver) {
  ScanStats stats;
  indexOrphans(resolver, stats);
  std::map<int64_t, std::string> vol_state;
  for (const auto& v : volumes()) vol_state[v.id] = v.state;
  for (const auto& f : files()) {
    const auto v = vol_state.find(f.volume_id);
    if (v == vol_state.end() || !isOnline(v->second)) continue;
    const fs::path p = fromUtf8(f.path);
    std::error_code ec;
    if (f.state == "deleting") {
      fs::remove(p, ec);
      deleteFile(f.id);
      ++stats.deletes_finished;
      continue;
    }
    if (!fs::exists(p, ec)) {
      // 행은 지우지 않는다 — 증거 잠금(rec_files.locked 가 유일한 기록) · 교체 디스크를 받아들이며 남긴 잃은 행이 흔적 없이 사라지지
      // 않게. 없는 녹화만 타임라인에서 빼고(세그먼트 · span), 행은 보존이 기간 · DEK 파기 계수와 함께 지운다(PRD R2.3 · R2.6).
      const bool had_segments = !segmentsOfFile(f.id).empty();
      if (had_segments) dropSegments(f.id);
      if (had_segments || f.locked) {
        ++stats.missing_rows;
        stats.missing.push_back({f.id, f.camera_id, f.start_us, f.end_us, f.locked != 0});
      }
      continue;
    }
    if (f.state != "open") continue;
    uint64_t from = kFileHeaderSize;
    int64_t end_us = f.end_us, size = f.size;
    for (const auto& s : segmentsOfFile(f.id)) {
      from = std::max<uint64_t>(from, static_cast<uint64_t>(s.offset + s.length));
      end_us = std::max(end_us, s.end_us);
    }
    std::string state = "damaged";
    std::optional<int64_t> last_seq;
    RecoveredFile done{f.id, f.camera_id};
    try {
      auto r = recoverFile(p, resolver, from);
      done.truncated_bytes = r.truncated_bytes;
      done.auth_failed = r.auth_failed;
      {
        WriteLock lk(*this);
        Tx tx(w_);
        for (const auto& s : r.segments) {
          insertSegment(w_, segmentRowOf(f, s));
          end_us = std::max(end_us, s.end_us);
        }
        tx.commit();
      }
      size = static_cast<int64_t>(r.valid_end);
      last_seq = r.last_seq;
      // 꼬리 잘림은 비정상 종료의 정상 결과이다. 정상 레코드 사이의 인증 실패 · seq 틈은 손상이다.
      state = r.auth_failed > 0 || r.seq_gaps > 0 ? "damaged" : r.closed ? "closed" : "recovered";
    } catch (const KeyMissing&) {
      ++stats.key_missing;
    } catch (const std::exception&) {
    }
    if (state == "damaged") ++stats.damaged;
    if (state == "recovered") ++stats.recovered;
    updateFile(f.id, end_us, size, state, last_seq);
    done.state = state;
    stats.files.push_back(std::move(done));
  }
  return stats;
}

}  // namespace nvr::store
