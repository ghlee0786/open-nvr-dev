// recindex.db v2(캐시): 스키마 · spans 병합 · 세그먼트 조회 · 달력 · 파일 삭제(배치 · deleting) · file_id 고수위 ·
// 재구축(삭제 · quick_check 실패 · 옛 판) · reconcile(고아 .nvb · 없는 파일 · open 행) · 이전 판 사본 DB 로 녹화.
#include <fstream>
#include <map>
#include <optional>
#include <random>
#include <set>

#include <sqlite3.h>

#include "nvrcore/time.h"
#include "nvrstore/file_id_allocator.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"
#include "test_util.h"

namespace nvr::store::test {

// block_test.cpp 의 V2 시험 도구
std::shared_ptr<const DataKey> makeKey(kc_suite suite, uint8_t seed, uint64_t key_id);
KeyResolver resolverOf(std::shared_ptr<const DataKey> key);
std::vector<uint8_t> readBytes(const std::filesystem::path& p);

namespace {

namespace fs = std::filesystem;

constexpr int64_t kSec = 1'000'000;
const std::string kCam = "0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10";
const std::string kCam2 = "7e0d9a44-63f2-4b1e-8d1c-2a9b7c6d5e4f";

// RecIndex 와 따로 연 연결로 질의해 첫 열을 문자열로 돌려준다(스키마 확인 · 시험의 상태 조작용).
std::vector<std::string> sql(const fs::path& db_path, const std::string& q) {
  sqlite3* db = nullptr;
  EXPECT_EQ(sqlite3_open(nvr::test::utf8Path(db_path).c_str(), &db), SQLITE_OK);
  sqlite3_busy_timeout(db, 5000);
  sqlite3_stmt* st = nullptr;
  std::vector<std::string> out;
  EXPECT_EQ(sqlite3_prepare_v2(db, q.c_str(), -1, &st, nullptr), SQLITE_OK) << sqlite3_errmsg(db) << " — " << q;
  int rc;
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    const auto* t = sqlite3_column_text(st, 0);
    out.emplace_back(t ? reinterpret_cast<const char*>(t) : "");
  }
  EXPECT_EQ(rc, SQLITE_DONE) << sqlite3_errmsg(db);
  sqlite3_finalize(st);
  sqlite3_close(db);
  return out;
}

struct Nvb {
  uint64_t id = 0;
  fs::path path;
  std::vector<SegmentSummary> segs;
};

class RecIndexTest : public StoreTest {
 protected:
  void SetUp() override {
    StoreTest::SetUp();
    db_path_ = tmp_.path() / "db" / "recindex.db";
    vol_ = tmp_.path() / "vol0";
    key_ = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
    idx_ = RecIndex::open(db_path_);
  }
  void reopen() {
    idx_.reset();
    idx_ = RecIndex::open(db_path_);
  }

  SegmentRow seg(int64_t file_id, int64_t start, int64_t end, int kind = 1, const std::string& cam = kCam) {
    SegmentRow s;
    s.camera_id = cam;
    s.stream = 0;
    s.file_id = file_id;
    s.seg_no = seg_no_++;
    s.start_us = start;
    s.end_us = end;
    s.offset = 4096;
    s.length = 1000;
    s.frames = 120;
    s.kind = kind;
    return s;
  }
  FileRow file(int64_t id, int64_t start = 0) {
    FileRow f;
    f.id = id;
    f.camera_id = kCam;
    f.path = "x/" + std::to_string(id) + ".nvb";
    f.day = "20261005";
    f.start_us = start ? start : day_;
    return f;
  }

  // 볼륨에 v2 .nvb 하나를 쓴다(1초 세그먼트 · 30fps). close 가 false 면 마지막 세그먼트를 닫은 뒤의 바이트만 남긴
  // 파일(FILE_END 없음 — 쓰는 도중 꺼진 것)을 만든다. cut 이 있으면 그 길이로 자른다.
  Nvb writeNvb(uint64_t id, int64_t start_us, int segments, bool close, std::optional<uint64_t> cut = std::nullopt) {
    Nvb n;
    n.id = id;
    n.path = recFilePath(vol_, kCam, "20261001", id);
    fs::create_directories(n.path.parent_path());
    FileHeaderInfo h;
    h.camera = *nvr::Uuid::parse(kCam);
    h.node = *nvr::Uuid::parse("11111111-2222-4333-8444-555555555555");
    h.file_id = id;
    h.created_us = start_us;
    const fs::path at = close ? n.path : tmp_.path() / "writing.nvb";
    fs::remove(at);
    auto w = BlockWriter::create(at, h, key_);
    std::mt19937 rng(static_cast<uint32_t>(id));
    int64_t ts = start_us;
    for (int s = 0; s < segments; ++s) {
      w->beginSegment(SegmentInfo{ts, nvr::Codec::H264, 640, 360, 30, kParams});
      for (int i = 0; i < 30; ++i, ts += 33'333) w->writeFrame(makeFrame(rng, ts, i == 0));
      n.segs.push_back(w->endSegment());
    }
    if (close) {
      w->close(CloseReason::Stop);
    } else {
      fs::copy_file(at, n.path);  // endSegment 가 OS 로 내보낸 바이트까지
      if (cut) fs::resize_file(n.path, *cut);
    }
    return n;
  }
  // 녹화기가 세그먼트를 닫을 때처럼 색인한다.
  void indexNvb(const Nvb& n, int64_t vol_id, const std::string& state = "closed") {
    FileRow f = file(static_cast<int64_t>(n.id), n.segs.front().start_us);
    f.volume_id = vol_id;
    f.path = nvr::test::utf8Path(n.path);
    f.day = "20261001";
    f.key_id = 42;
    f.state = state;
    idx_->createFile(f);
    for (const auto& s : n.segs) idx_->addSegment(rowOf(n, s));
  }
  static SegmentRow rowOf(const Nvb& n, const SegmentSummary& s) {
    SegmentRow r;
    r.camera_id = kCam;
    r.file_id = static_cast<int64_t>(n.id);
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
  static void expectSameSegments(const std::vector<SegmentRow>& a, const std::vector<SegmentRow>& b) {
    ASSERT_EQ(a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i) {
      SCOPED_TRACE("segment " + std::to_string(i));
      EXPECT_EQ(a[i].camera_id, b[i].camera_id);
      EXPECT_EQ(a[i].stream, b[i].stream);
      EXPECT_EQ(a[i].file_id, b[i].file_id);
      EXPECT_EQ(a[i].seg_no, b[i].seg_no);
      EXPECT_EQ(a[i].start_us, b[i].start_us);
      EXPECT_EQ(a[i].end_us, b[i].end_us);
      EXPECT_EQ(a[i].offset, b[i].offset);
      EXPECT_EQ(a[i].length, b[i].length);
      EXPECT_EQ(a[i].frames, b[i].frames);
      EXPECT_EQ(a[i].kind, b[i].kind);
      EXPECT_EQ(a[i].has_event, b[i].has_event);
      EXPECT_EQ(a[i].time_flags, b[i].time_flags);
      EXPECT_EQ(a[i].keyframes, b[i].keyframes);
    }
  }
  static void expectSameSpans(const std::vector<SpanRow>& a, const std::vector<SpanRow>& b) {
    ASSERT_EQ(a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i) {
      EXPECT_EQ(a[i].start_us, b[i].start_us) << i;
      EXPECT_EQ(a[i].end_us, b[i].end_us) << i;
      EXPECT_EQ(a[i].kind, b[i].kind) << i;
    }
  }

  fs::path db_path_, vol_;
  std::shared_ptr<const DataKey> key_;
  std::unique_ptr<RecIndex> idx_;
  int64_t seg_no_ = 0;
  const int64_t day_ = nvr::dayStartUs("20261005");
};

TEST_F(RecIndexTest, SchemaV2IsWalAndReopens) {
  EXPECT_TRUE(idx_->needsRebuild());  // 처음 만든 DB
  EXPECT_TRUE(idx_->movedAside().empty());
  EXPECT_EQ(sql(db_path_, "PRAGMA journal_mode"), std::vector<std::string>{"wal"});
  EXPECT_EQ(sql(db_path_, "SELECT v FROM meta WHERE k='schema_version'"), std::vector<std::string>{"2"});
  const auto t = sql(db_path_, "SELECT name FROM sqlite_master WHERE type='table'");
  const std::set<std::string> tables(t.begin(), t.end());
  for (const char* name : {"meta", "volumes", "rec_files", "segments", "spans"}) EXPECT_TRUE(tables.count(name)) << name;
  // 키는 keys.db, 북마크는 nvr.db(S4 · U-046) — 새 recindex 에는 옛 거울 표를 만들지 않는다
  for (const char* name : {"keys", "bookmarks"}) EXPECT_FALSE(tables.count(name)) << name;
  EXPECT_FALSE(tables.count("events"));  // 이벤트는 events.db
  const auto i = sql(db_path_, "SELECT name FROM sqlite_master WHERE type='index'");
  const std::set<std::string> indexes(i.begin(), i.end());
  for (const char* name : {"rf_cam_time", "rf_key", "rf_vol_time", "seg_cam_time", "seg_file"})
    EXPECT_TRUE(indexes.count(name)) << name;

  const int64_t v = idx_->ensureVolume(tmp_.path() / "vol1", "record");
  EXPECT_EQ(idx_->ensureVolume(tmp_.path() / "vol1", "record"), v);
  const int64_t spare = idx_->ensureVolume(tmp_.path() / "vol2", "spare");
  EXPECT_NE(spare, v);
  idx_->setVolumeState(spare, "offline", 123);
  auto vols = idx_->volumes();
  ASSERT_EQ(vols.size(), 2u);
  EXPECT_EQ(vols[0].state, "active");
  EXPECT_EQ(vols[0].max_use_pct, 95);
  EXPECT_EQ(vols[1].role, "spare");
  EXPECT_EQ(vols[1].state, "offline");
  EXPECT_EQ(vols[1].state_us, 123);
  EXPECT_FALSE(RecIndex::isOnline(vols[1].state));
  EXPECT_THROW(idx_->ensureVolume(tmp_.path() / "vol3", "bogus"), std::runtime_error);

  reopen();
  EXPECT_FALSE(idx_->needsRebuild());
  EXPECT_EQ(idx_->ensureVolume(tmp_.path() / "vol1", "record"), v);
}

TEST_F(RecIndexTest, AddSegmentGrowsAndSplitsSpans) {
  idx_->addSegment(seg(1, day_, day_ + 4 * kSec));
  auto sp = idx_->spans(kCam, 0, day_, day_ + 3600 * kSec);
  ASSERT_EQ(sp.size(), 1u);
  EXPECT_EQ(sp[0].end_us, day_ + 4 * kSec);

  // 간격 0.5초 → 같은 span 이 늘어난다
  idx_->addSegment(seg(1, day_ + 4'500'000, day_ + 8'500'000));
  sp = idx_->spans(kCam, 0, day_, day_ + 3600 * kSec);
  ASSERT_EQ(sp.size(), 1u);
  EXPECT_EQ(sp[0].start_us, day_);
  EXPECT_EQ(sp[0].end_us, day_ + 8'500'000);

  // 간격 2.5초 → 새 span
  idx_->addSegment(seg(1, day_ + 11 * kSec, day_ + 15 * kSec));
  // 간격이 꼭 2초면 '2초 미만' 이 아니므로 새 span
  idx_->addSegment(seg(1, day_ + 17 * kSec, day_ + 21 * kSec));
  // 간격 1초지만 kind 가 다르면 새 span
  idx_->addSegment(seg(1, day_ + 22 * kSec, day_ + 26 * kSec, 3));
  sp = idx_->spans(kCam, 0, day_, day_ + 3600 * kSec);
  ASSERT_EQ(sp.size(), 4u);
  EXPECT_EQ(sp[1].start_us, day_ + 11 * kSec);
  EXPECT_EQ(sp[2].start_us, day_ + 17 * kSec);
  EXPECT_EQ(sp[3].kind, 3);

  // 다른 스트림 · 카메라는 따로
  EXPECT_TRUE(idx_->spans(kCam, 1, day_, day_ + 3600 * kSec).empty());
  EXPECT_TRUE(idx_->spans(kCam2, 0, day_, day_ + 3600 * kSec).empty());
  // 구간 질의는 겹치는 span 만
  EXPECT_EQ(idx_->spans(kCam, 0, day_ + 12 * kSec, day_ + 18 * kSec).size(), 2u);
}

TEST_F(RecIndexTest, SegmentQueriesKeyframesBlobAndTimeFlags) {
  auto s0 = seg(5, day_, day_ + 4 * kSec);
  s0.keyframes = {{day_, 4096}, {day_ + 1 * kSec, 90000}, {day_ - 5, (uint64_t{1} << 40) + 3}};
  s0.time_flags = kTimeFlagClockUnsynced | kTimeFlagDiscontinuity;
  idx_->addSegment(s0);
  idx_->addSegment(seg(5, day_ + 4 * kSec, day_ + 8 * kSec));
  idx_->addSegment(seg(5, day_ + 8 * kSec, day_ + 12 * kSec));
  idx_->addSegment(seg(6, day_ + 12 * kSec, day_ + 16 * kSec));

  auto all = idx_->segments(kCam, 0, day_, day_ + 100 * kSec);
  ASSERT_EQ(all.size(), 4u);
  EXPECT_EQ(all[0].keyframes, s0.keyframes);
  EXPECT_EQ(all[0].time_flags, 3);
  EXPECT_EQ(all[1].time_flags, 0);
  EXPECT_EQ(all[0].file_id, 5);
  EXPECT_EQ(all[0].offset, 4096);
  EXPECT_EQ(idx_->segments(kCam, 0, day_ + 5 * kSec, day_ + 6 * kSec).size(), 1u);
  EXPECT_EQ(idx_->segmentsOfFile(5).size(), 3u);
  EXPECT_EQ(idx_->segmentsOfFile(6).size(), 1u);

  auto at = idx_->segmentAtOrBefore(kCam, 0, day_ + 6 * kSec);
  ASSERT_TRUE(at);
  EXPECT_EQ(at->start_us, day_ + 4 * kSec);
  EXPECT_FALSE(idx_->segmentAtOrBefore(kCam, 0, day_ - 1));
  auto next = idx_->nextSegment(kCam, 0, at->start_us);
  ASSERT_TRUE(next);
  EXPECT_EQ(next->start_us, day_ + 8 * kSec);
  auto prev = idx_->prevSegment(kCam, 0, at->start_us);
  ASSERT_TRUE(prev);
  EXPECT_EQ(prev->start_us, day_);
}

TEST_F(RecIndexTest, CreateFileTakesIdAndKeepsHighWater) {
  EXPECT_EQ(idx_->fileIdHighWater(), 0);
  EXPECT_EQ(idx_->createFile(file(10)), 10);
  EXPECT_THROW(idx_->createFile(file(10)), std::runtime_error);  // 같은 id 는 덮어쓰지 않는다
  EXPECT_EQ(idx_->createFile(file(7)), 7);
  EXPECT_EQ(idx_->fileIdHighWater(), 10);
  auto f = idx_->fileById(10);
  ASSERT_TRUE(f);
  EXPECT_EQ(f->day, "20261005");
  EXPECT_EQ(f->path, "x/10.nvb");
  EXPECT_FALSE(f->last_seq);

  idx_->updateFile(10, day_ + 5, 999, "closed", 77);
  f = idx_->fileById(10);
  EXPECT_EQ(f->state, "closed");
  EXPECT_EQ(f->last_seq, 77);
  idx_->updateFile(10, day_ + 6, 1000, "closed");  // last_seq 를 주지 않으면 그대로
  EXPECT_EQ(idx_->fileById(10)->last_seq, 77);

  // 가장 큰 id 를 지워도 고수위가 남는다 — id 를 주지 않는 옛 호출부도 다시 쓰지 않는다.
  idx_->deleteFile(10);
  EXPECT_EQ(idx_->fileIdHighWater(), 10);
  FileRow legacy = file(0);
  legacy.day.clear();  // 비우면 start_us 의 UTC 날짜
  EXPECT_EQ(idx_->createFile(legacy), 11);
  EXPECT_EQ(idx_->fileById(11)->day, "20261005");
  reopen();
  EXPECT_EQ(idx_->fileIdHighWater(), 11);
  EXPECT_EQ(sql(db_path_, "SELECT v FROM meta WHERE k='file_id_hw'"), std::vector<std::string>{"11"});
}

TEST_F(RecIndexTest, DeleteFileRepairsSpansAndMarksDeleting) {
  const int64_t f1 = idx_->createFile(file(1));
  const int64_t f2 = idx_->createFile(file(2));
  const int64_t f3 = idx_->createFile(file(3));
  idx_->addSegment(seg(f1, day_, day_ + 4 * kSec));
  idx_->addSegment(seg(f1, day_ + 4 * kSec, day_ + 8 * kSec));
  idx_->addSegment(seg(f2, day_ + 8 * kSec, day_ + 12 * kSec));
  idx_->addSegment(seg(f2, day_ + 12 * kSec, day_ + 16 * kSec));
  idx_->addSegment(seg(f3, day_ + 16 * kSec, day_ + 20 * kSec));
  ASSERT_EQ(idx_->spans(kCam, 0, day_, day_ + 100 * kSec).size(), 1u);

  idx_->markDeleting(f3);
  EXPECT_EQ(idx_->files("deleting").size(), 1u);
  EXPECT_EQ(idx_->files().size(), 3u);

  // 가운데 파일을 지우면 span 이 둘로 갈린다.
  idx_->deleteFile(f2);
  EXPECT_FALSE(idx_->fileById(f2));
  EXPECT_EQ(idx_->segments(kCam, 0, day_, day_ + 100 * kSec).size(), 3u);
  auto sp = idx_->spans(kCam, 0, day_, day_ + 100 * kSec);
  ASSERT_EQ(sp.size(), 2u);
  EXPECT_EQ(sp[0].start_us, day_);
  EXPECT_EQ(sp[0].end_us, day_ + 8 * kSec);
  EXPECT_EQ(sp[1].start_us, day_ + 16 * kSec);
  EXPECT_EQ(sp[1].end_us, day_ + 20 * kSec);

  // 맨 앞 파일 → 뒤 span 만 남는다.
  idx_->deleteFile(f1);
  sp = idx_->spans(kCam, 0, day_, day_ + 100 * kSec);
  ASSERT_EQ(sp.size(), 1u);
  EXPECT_EQ(sp[0].start_us, day_ + 16 * kSec);

  // span 가운데 · 끝을 차지한 파일(긴 span 의 앞뒤 조각만 다시 잇는다)
  const int64_t a = idx_->createFile(file(4)), b = idx_->createFile(file(5));
  idx_->addSegment(seg(a, day_ + 20 * kSec, day_ + 21 * kSec));
  idx_->addSegment(seg(b, day_ + 21 * kSec, day_ + 25 * kSec));
  idx_->addSegment(seg(a, day_ + 25 * kSec, day_ + 26 * kSec));  // 파일 a 가 b 를 사이에 두고 걸침
  ASSERT_EQ(idx_->spans(kCam, 0, day_, day_ + 100 * kSec).size(), 1u);
  idx_->deleteFile(a);
  sp = idx_->spans(kCam, 0, day_, day_ + 100 * kSec);
  ASSERT_EQ(sp.size(), 1u);
  EXPECT_EQ(sp[0].start_us, day_ + 16 * kSec);
  EXPECT_EQ(sp[0].end_us, day_ + 25 * kSec);
  idx_->deleteFile(b);
  idx_->deleteFile(f3);
  EXPECT_TRUE(idx_->spans(kCam, 0, day_, day_ + 100 * kSec).empty());
  EXPECT_TRUE(idx_->files().empty());
}

TEST_F(RecIndexTest, DeleteFileRemovesMoreThanOneBatch) {
  const int64_t big = idx_->createFile(file(1)), other = idx_->createFile(file(2));
  constexpr int kRows = 5000 + 1234;
  for (int i = 0; i < kRows; ++i) idx_->addSegment(seg(big, day_ + i * 4 * kSec, day_ + (i + 1) * 4 * kSec));
  idx_->addSegment(seg(other, day_ + (kRows + 10) * 4 * kSec, day_ + (kRows + 11) * 4 * kSec));
  idx_->deleteFile(big);
  EXPECT_TRUE(idx_->segmentsOfFile(big).empty());
  EXPECT_EQ(idx_->segmentsOfFile(other).size(), 1u);
  auto sp = idx_->spans(kCam, 0, 0, INT64_MAX);
  ASSERT_EQ(sp.size(), 1u);
  EXPECT_EQ(sp[0].start_us, day_ + (kRows + 10) * 4 * kSec);
}

// 옛 판이 만든 keys · bookmarks 표가 있는 recindex 는 그대로 연다 — 지우지 않는다(옛 판으로 되돌려도 표가 있다, S4).
TEST_F(RecIndexTest, OldMirrorTablesAreKeptNotDropped) {
  idx_.reset();
  sql(db_path_, "CREATE TABLE keys (id INTEGER PRIMARY KEY, camera_id TEXT, day TEXT, suite INTEGER, wrapped BLOB, "
                "kek_id TEXT, created_us INTEGER, UNIQUE(camera_id, day))");
  sql(db_path_, "CREATE TABLE bookmarks (id TEXT PRIMARY KEY, camera_id TEXT, start_us INTEGER, end_us INTEGER, "
                "title TEXT, note TEXT, created_by TEXT, locked INTEGER)");
  sql(db_path_, "INSERT INTO keys(id, camera_id, day, suite) VALUES(7, 'c', '20261005', 1)");
  idx_ = RecIndex::open(db_path_);
  EXPECT_TRUE(idx_->movedAside().empty());
  const auto t = sql(db_path_, "SELECT name FROM sqlite_master WHERE type='table'");
  const std::set<std::string> tables(t.begin(), t.end());
  EXPECT_TRUE(tables.count("keys"));
  EXPECT_TRUE(tables.count("bookmarks"));
  EXPECT_EQ(sql(db_path_, "SELECT COUNT(*) FROM keys"), std::vector<std::string>{"1"});
}

TEST_F(RecIndexTest, CalendarUsesLocalDays) {
  // 10-05 01:00~02:00 UTC 녹화
  idx_->addSegment(seg(1, day_ + 3600 * kSec, day_ + 7200 * kSec));
  auto utc = idx_->calendar(kCam, 2026, 10, 0);
  EXPECT_EQ(utc.size(), 31u);
  EXPECT_TRUE(utc["2026-10-05"]);
  EXPECT_FALSE(utc["2026-10-06"]);
  EXPECT_FALSE(utc["2026-10-04"]);
  // 미국 서부(−420분)면 10-05 01:00 UTC 녹화는 10-04 현지
  auto pdt = idx_->calendar(kCam, 2026, 10, -420);
  EXPECT_TRUE(pdt["2026-10-04"]);
  EXPECT_FALSE(pdt["2026-10-05"]);
  EXPECT_EQ(idx_->calendar(kCam, 2026, 2, 0).size(), 28u);
  EXPECT_THROW(idx_->calendar(kCam, 2026, 13, 0), std::invalid_argument);
}

// recindex.db 를 지우고 다시 열면 .nvb 만으로 같은 세그먼트 · span 이 나온다. has_event 는 events.db 로 다시 계산한다.
TEST_F(RecIndexTest, RebuildAfterDeleteGivesSameSegmentsAndSpans) {
  const int64_t vol = idx_->ensureVolume(vol_, "record");
  const int64_t t0 = day_;
  const auto a = writeNvb(1, t0, 3, true);
  const auto b = writeNvb(2, a.segs.back().end_us + 33'333, 2, true);  // 이어진 녹화
  const auto c = writeNvb(5, t0 + 600 * kSec, 2, true);                 // 떨어진 녹화 → span 둘
  for (const auto* n : {&a, &b, &c}) indexNvb(*n, vol);
  nvr::dto::Event ev;
  ev.id = "e1";
  ev.camera_id = kCam;
  ev.type = "motion";
  ev.start_us = ev.end_us = a.segs[1].start_us + 100'000;
  idx_->events().insert(ev);
  sql(db_path_, "UPDATE segments SET has_event=1 WHERE file_id=1 AND seg_no=1");
  const auto before = idx_->segments(kCam, 0, 0, INT64_MAX);
  const auto spans_before = idx_->spans(kCam, 0, 0, INT64_MAX);
  ASSERT_EQ(before.size(), 7u);
  ASSERT_EQ(spans_before.size(), 2u);

  idx_.reset();
  ASSERT_TRUE(fs::remove(db_path_));
  idx_ = RecIndex::open(db_path_);
  ASSERT_TRUE(idx_->needsRebuild());
  EXPECT_TRUE(idx_->segments(kCam, 0, 0, INT64_MAX).empty());
  EXPECT_EQ(idx_->ensureVolume(vol_, "record"), vol);
  const auto st = idx_->rebuild(resolverOf(key_));
  EXPECT_EQ(st.indexed, 3);
  EXPECT_EQ(st.damaged, 0);
  EXPECT_FALSE(idx_->needsRebuild());
  expectSameSegments(idx_->segments(kCam, 0, 0, INT64_MAX), before);
  expectSameSpans(idx_->spans(kCam, 0, 0, INT64_MAX), spans_before);
  auto f = idx_->fileById(1);
  ASSERT_TRUE(f);
  EXPECT_EQ(f->state, "closed");
  EXPECT_EQ(f->key_id, 42);
  EXPECT_EQ(f->day, "20261001");
  EXPECT_EQ(f->volume_id, vol);
  EXPECT_EQ(f->path, nvr::test::utf8Path(a.path));
  EXPECT_EQ(f->size, static_cast<int64_t>(fs::file_size(a.path)));
  EXPECT_TRUE(f->last_seq);
  EXPECT_EQ(f->start_us, a.segs.front().start_us);
  EXPECT_EQ(f->end_us, a.segs.back().end_us);
  EXPECT_EQ(sql(db_path_, "SELECT COUNT(*) FROM meta WHERE k='rebuilt_us'"), std::vector<std::string>{"1"});

  // 두 번 돌려도 같은 행을 다시 넣지 않는다.
  EXPECT_EQ(idx_->rebuild(resolverOf(key_)).indexed, 0);
  EXPECT_EQ(idx_->segments(kCam, 0, 0, INT64_MAX).size(), 7u);
}

// 깨진 DB 는 옆으로 옮기고 새로 만든다(quick_check · prepare 실패 모두).
TEST_F(RecIndexTest, QuickCheckFailureMovesAsideAndRebuilds) {
  const int64_t vol = idx_->ensureVolume(vol_, "record");
  const auto a = writeNvb(3, day_, 2, true);
  indexNvb(a, vol);
  for (int i = 0; i < 2000; ++i) idx_->addSegment(seg(99, day_ + (1000 + i) * kSec, day_ + (1001 + i) * kSec));
  const auto before = idx_->segmentsOfFile(3);
  idx_.reset();  // 마지막 연결이 닫히면 WAL 이 DB 로 합쳐진다
  {
    // 첫 쪽(스키마)은 두고 나머지 쪽을 덮어쓴다.
    auto bytes = readBytes(db_path_);
    ASSERT_GT(bytes.size(), 3u * 4096);
    std::fill(bytes.begin() + 4096, bytes.end(), uint8_t{0x5A});
    std::ofstream out(db_path_, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  idx_ = RecIndex::open(db_path_);
  EXPECT_TRUE(idx_->needsRebuild());
  ASSERT_FALSE(idx_->movedAside().empty());
  EXPECT_TRUE(fs::exists(idx_->movedAside()));
  EXPECT_NE(idx_->movedAside().filename().string().find("recindex.db.bad-"), std::string::npos);
  idx_->ensureVolume(vol_, "record");
  EXPECT_EQ(idx_->rebuild(resolverOf(key_)).indexed, 1);
  expectSameSegments(idx_->segmentsOfFile(3), before);
}

// 옛 판(meta 표 없음) DB 는 옮겨 두고, 다시 만들 수 없는 events 행은 먼저 events.db 로 옮긴다.
TEST_F(RecIndexTest, OldVersionMovesAsideAndMigratesEvents) {
  idx_.reset();
  fs::remove(db_path_);
  sql(db_path_,
      "CREATE TABLE volumes(id INTEGER PRIMARY KEY, path TEXT UNIQUE, role TEXT, max_use_pct INTEGER, reserve_gb INTEGER,"
      " state TEXT)");
  sql(db_path_,
      "CREATE TABLE events(id TEXT PRIMARY KEY, camera_id TEXT, type TEXT, severity INTEGER, start_us INTEGER,"
      " end_us INTEGER, source TEXT, data TEXT, snapshot_path TEXT, clip_path TEXT, acked_by TEXT, acked_us INTEGER)");
  sql(db_path_, "INSERT INTO events(id,camera_id,type,severity,start_us,end_us) VALUES('old1','" + kCam +
                    "','motion',2,1000,1000)");
  idx_ = RecIndex::open(db_path_);
  EXPECT_TRUE(idx_->needsRebuild());
  EXPECT_FALSE(idx_->movedAside().empty());
  auto ev = idx_->events().byId("old1");
  ASSERT_TRUE(ev);
  EXPECT_EQ(ev->severity, 2);
  EXPECT_EQ(sql(db_path_, "SELECT v FROM meta WHERE k='schema_version'"), std::vector<std::string>{"2"});
}

// 시작 때 맞추기: 고아 .nvb(닫힘 · 안 닫힘) 색인, 파일이 없는 행 삭제, open 행 복구, deleting 행 마저 삭제,
// offline 볼륨은 그대로, DEK 가 없는 고아는 damaged.
TEST_F(RecIndexTest, ReconcileIndexesOrphansAndFixesRows) {
  const int64_t vol = idx_->ensureVolume(vol_, "record");
  const auto known = writeNvb(1, day_, 2, true);
  indexNvb(known, vol);
  const auto orphan_closed = writeNvb(2, day_ + 100 * kSec, 2, true);
  const auto orphan_open = writeNvb(3, day_ + 200 * kSec, 3, false);
  const uint64_t cut = orphan_open.segs.back().offset + orphan_open.segs.back().length / 2;  // 마지막 세그먼트 중간
  const auto orphan_cut = writeNvb(4, day_ + 300 * kSec, 3, false, cut);
  // open 행: 첫 세그먼트만 색인된 채 꺼졌다.
  const auto open = writeNvb(6, day_ + 400 * kSec, 3, false);
  {
    FileRow f = file(6, open.segs.front().start_us);
    f.volume_id = vol;
    f.path = nvr::test::utf8Path(open.path);
    f.key_id = 42;
    idx_->createFile(f);
    idx_->addSegment(rowOf(open, open.segs[0]));
  }
  // 파일이 없는 행 · deleting 행(파일은 아직 있다)
  FileRow gone = file(7);
  gone.volume_id = vol;
  gone.path = nvr::test::utf8Path(vol_ / "rec" / "nope.nvb");
  idx_->createFile(gone);
  const auto deleting = writeNvb(8, day_ + 500 * kSec, 1, true);
  indexNvb(deleting, vol);
  idx_->markDeleting(8);
  // DEK 가 없는(파기된) 고아
  const auto saved = key_;
  key_ = makeKey(KC_SUITE_ARIA256_GCM, 2, 43);
  const auto shredded = writeNvb(9, day_ + 600 * kSec, 1, true);
  key_ = saved;
  // offline 볼륨의 행은 파일이 없어도 그대로
  const int64_t off = idx_->ensureVolume(tmp_.path() / "vol-off", "record");
  idx_->setVolumeState(off, "offline", 1);
  FileRow away = file(10);
  away.volume_id = off;
  idx_->createFile(away);

  const auto st = idx_->reconcile(resolverOf(key_));
  EXPECT_EQ(st.indexed, 4);  // 2 · 3 · 4 · 9
  EXPECT_EQ(st.recovered, 3);  // 3 · 4(고아) · 6(open 행)
  EXPECT_EQ(st.key_missing, 1);
  EXPECT_EQ(st.damaged, 1);
  EXPECT_EQ(st.missing_rows, 0);  // 행 7 은 세그먼트가 없어 타임라인에서 뺄 것이 없다(행은 남김 — 리뷰 3a64)
  EXPECT_EQ(st.deletes_finished, 1);
  // recoverFile 을 부른 파일마다 감사용 결과(S5 R2): 잘린 고아 3 · 4, open 행 6(복구) · DEK 없는 9 는 고아 색인에서 닫힌 파일로
  // 보지 못해 recoverFile 전에 key_missing — 목록에 없다.
  std::map<int64_t, std::string> got;
  for (const auto& f : st.files) got[f.file_id] = f.state;
  EXPECT_EQ(got, (std::map<int64_t, std::string>{{3, "recovered"}, {4, "recovered"}, {6, "recovered"}}));
  for (const auto& f : st.files) EXPECT_EQ(f.camera_id, kCam);

  EXPECT_EQ(idx_->fileById(2)->state, "closed");
  EXPECT_EQ(idx_->segmentsOfFile(2).size(), 2u);
  EXPECT_EQ(idx_->fileById(3)->state, "recovered");
  EXPECT_EQ(idx_->segmentsOfFile(3).size(), 3u);
  EXPECT_EQ(idx_->fileById(4)->state, "recovered");
  EXPECT_EQ(idx_->segmentsOfFile(4).size(), 3u);  // 잘린 세그먼트는 복구가 SEG_END 로 닫는다
  EXPECT_TRUE(BlockReader::open(orphan_open.path, resolverOf(key_))->readFileEnd());  // 복구가 닫았다
  auto f6 = idx_->fileById(6);
  EXPECT_EQ(f6->state, "recovered");
  EXPECT_TRUE(f6->last_seq);
  EXPECT_EQ(f6->size, static_cast<int64_t>(fs::file_size(open.path)));
  EXPECT_EQ(idx_->segmentsOfFile(6).size(), 3u);
  EXPECT_EQ(f6->end_us, open.segs.back().end_us);
  EXPECT_TRUE(idx_->fileById(7));  // 파일이 없는 행은 지우지 않는다(보존이 기간 뒤 지움 — 리뷰 3a64)
  EXPECT_FALSE(idx_->fileById(8));
  EXPECT_FALSE(fs::exists(deleting.path));
  EXPECT_EQ(idx_->fileById(9)->state, "damaged");
  EXPECT_TRUE(fs::exists(shredded.path));  // 손상 · 키 없음은 지우지 않는다
  EXPECT_TRUE(idx_->fileById(10));
  EXPECT_EQ(idx_->fileById(1)->state, "closed");

  // 다시 돌리면 할 일이 없다.
  const auto again = idx_->reconcile(resolverOf(key_));
  EXPECT_EQ(again.indexed + again.recovered + again.missing_rows + again.deletes_finished, 0);
}

// DB 를 이전 판 사본으로 바꾼 뒤 녹화해도 볼륨의 .nvb 를 덮어쓰지 않는다(FileIdAllocator 가 볼륨을 훑는다).
TEST_F(RecIndexTest, OldCopyOfDatabaseNeverOverwritesFiles) {
  idx_->ensureVolume(vol_, "record");
  auto record = [&](int64_t start) {
    FileIdAllocator ids(*idx_);
    const uint64_t id = ids.next();
    auto n = writeNvb(id, start, 1, true);
    indexNvb(n, idx_->ensureVolume(vol_, "record"));
    return n;
  };
  const auto first = record(day_);
  idx_.reset();
  const fs::path copy = tmp_.path() / "old-copy.db";
  fs::copy_file(db_path_, copy);
  idx_ = RecIndex::open(db_path_);
  std::vector<Nvb> later;
  for (int i = 1; i <= 3; ++i) later.push_back(record(day_ + i * 100 * kSec));
  std::vector<std::vector<uint8_t>> bytes;
  for (const auto& n : later) bytes.push_back(readBytes(n.path));
  idx_.reset();
  fs::copy_file(copy, db_path_, fs::copy_options::overwrite_existing);

  idx_ = RecIndex::open(db_path_);
  EXPECT_EQ(idx_->fileIdHighWater(), static_cast<int64_t>(first.id));  // 사본은 뒤 파일들을 모른다
  FileIdAllocator ids(*idx_);
  EXPECT_EQ(ids.highWater(), later.back().id);
  const auto next = record(day_ + 900 * kSec);  // 배타 생성이 실패하지 않는다
  EXPECT_GT(next.id, later.back().id);
  for (size_t i = 0; i < later.size(); ++i) EXPECT_EQ(readBytes(later[i].path), bytes[i]) << later[i].id;
  EXPECT_EQ(listRecFiles(vol_).size(), 5u);
}

}  // namespace
}  // namespace nvr::store::test
