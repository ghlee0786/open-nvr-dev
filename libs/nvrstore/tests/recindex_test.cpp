// recindex.db: 스키마 · spans 병합 · 세그먼트 조회 · 이벤트 검색(tod · 커서) · 달력 · 파일 삭제 정리(PRD R2.3).
#include <set>

#include <sqlite3.h>

#include "nvrcore/time.h"
#include "nvrstore/recindex.h"
#include "test_util.h"

namespace nvr::store::test {
namespace {

constexpr int64_t kSec = 1'000'000;
const std::string kCam = "0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10";
const std::string kCam2 = "7e0d9a44-63f2-4b1e-8d1c-2a9b7c6d5e4f";

class RecIndexTest : public StoreTest {
 protected:
  void SetUp() override {
    StoreTest::SetUp();
    idx_ = RecIndex::open(tmp_.path() / "db" / "recindex.db");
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
  nvr::dto::Event event(const std::string& id, const std::string& cam, const std::string& type, int sev, int64_t ts) {
    nvr::dto::Event e;
    e.id = id;
    e.camera_id = cam;
    e.type = type;
    e.severity = sev;
    e.start_us = e.end_us = ts;
    e.source = "test";
    e.data = {{"n", 1}};
    return e;
  }

  std::unique_ptr<RecIndex> idx_;
  int64_t seg_no_ = 0;
  const int64_t day_ = nvr::dayStartUs("20261005");
};

TEST_F(RecIndexTest, SchemaIsWalAndReopens) {
  sqlite3_stmt* st = nullptr;
  ASSERT_EQ(sqlite3_prepare_v2(idx_->handle(), "PRAGMA journal_mode", -1, &st, nullptr), SQLITE_OK);
  ASSERT_EQ(sqlite3_step(st), SQLITE_ROW);
  EXPECT_STREQ(reinterpret_cast<const char*>(sqlite3_column_text(st, 0)), "wal");
  sqlite3_finalize(st);
  for (const char* t : {"volumes", "keys", "rec_files", "segments", "spans", "events", "bookmarks"}) {
    ASSERT_EQ(sqlite3_prepare_v2(idx_->handle(), "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?", -1, &st,
                                 nullptr),
              SQLITE_OK);
    sqlite3_bind_text(st, 1, t, -1, SQLITE_STATIC);
    EXPECT_EQ(sqlite3_step(st), SQLITE_ROW) << t;
    sqlite3_finalize(st);
  }
  const int64_t v = idx_->ensureVolume(tmp_.path() / "vol1", "record");
  EXPECT_EQ(idx_->ensureVolume(tmp_.path() / "vol1", "record"), v);
  EXPECT_NE(idx_->ensureVolume(tmp_.path() / "vol2", "event"), v);
  idx_.reset();
  idx_ = RecIndex::open(tmp_.path() / "db" / "recindex.db");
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

TEST_F(RecIndexTest, SegmentQueriesAndKeyframesBlob) {
  auto s0 = seg(5, day_, day_ + 4 * kSec);
  s0.keyframes = {{day_, 4096}, {day_ + 1 * kSec, 90000}, {day_ - 5, (uint64_t{1} << 40) + 3}};
  idx_->addSegment(s0);
  idx_->addSegment(seg(5, day_ + 4 * kSec, day_ + 8 * kSec));
  idx_->addSegment(seg(5, day_ + 8 * kSec, day_ + 12 * kSec));

  auto all = idx_->segments(kCam, 0, day_, day_ + 100 * kSec);
  ASSERT_EQ(all.size(), 3u);
  EXPECT_EQ(all[0].keyframes, s0.keyframes);
  EXPECT_EQ(all[0].file_id, 5);
  EXPECT_EQ(all[0].offset, 4096);
  EXPECT_EQ(idx_->segments(kCam, 0, day_ + 5 * kSec, day_ + 6 * kSec).size(), 1u);

  auto at = idx_->segmentAtOrBefore(kCam, 0, day_ + 6 * kSec);
  ASSERT_TRUE(at);
  EXPECT_EQ(at->start_us, day_ + 4 * kSec);
  EXPECT_FALSE(idx_->segmentAtOrBefore(kCam, 0, day_ - 1));
  auto next = idx_->nextSegment(kCam, 0, at->start_us);
  ASSERT_TRUE(next);
  EXPECT_EQ(next->start_us, day_ + 8 * kSec);
  EXPECT_FALSE(idx_->nextSegment(kCam, 0, next->start_us));
  auto prev = idx_->prevSegment(kCam, 0, at->start_us);
  ASSERT_TRUE(prev);
  EXPECT_EQ(prev->start_us, day_);
}

TEST_F(RecIndexTest, DeleteFileCleansSegmentsAndSpans) {
  FileRow f;
  f.camera_id = kCam;
  f.path = "x/1.nvb";
  f.start_us = day_;
  const int64_t f1 = idx_->createFile(f);
  const int64_t f2 = idx_->createFile(f);
  EXPECT_GT(f2, f1);
  idx_->addSegment(seg(f1, day_, day_ + 4 * kSec));
  idx_->addSegment(seg(f1, day_ + 4 * kSec, day_ + 8 * kSec));
  idx_->addSegment(seg(f2, day_ + 8 * kSec, day_ + 12 * kSec));
  idx_->addSegment(seg(f2, day_ + 12 * kSec, day_ + 16 * kSec));
  ASSERT_EQ(idx_->spans(kCam, 0, day_, day_ + 100 * kSec).size(), 1u);

  idx_->updateFile(f1, day_ + 8 * kSec, 12345, "closed");
  auto row = idx_->fileById(f1);
  ASSERT_TRUE(row);
  EXPECT_EQ(row->state, "closed");
  EXPECT_EQ(row->size, 12345);
  EXPECT_EQ(idx_->files("closed").size(), 1u);
  EXPECT_EQ(idx_->files("open").size(), 1u);
  EXPECT_EQ(idx_->files().size(), 2u);

  idx_->deleteFile(f1);
  EXPECT_FALSE(idx_->fileById(f1));
  EXPECT_EQ(idx_->segments(kCam, 0, day_, day_ + 100 * kSec).size(), 2u);
  auto sp = idx_->spans(kCam, 0, day_, day_ + 100 * kSec);
  ASSERT_EQ(sp.size(), 1u);
  EXPECT_EQ(sp[0].start_us, day_ + 8 * kSec);
  EXPECT_EQ(sp[0].end_us, day_ + 16 * kSec);

  // 가장 큰 id 를 지워도 file_id 는 다시 쓰이지 않는다(AEAD 논스).
  idx_->deleteFile(f2);
  EXPECT_TRUE(idx_->spans(kCam, 0, day_, day_ + 100 * kSec).empty());
  EXPECT_GT(idx_->createFile(f), f2);
}

TEST_F(RecIndexTest, KeysTable) {
  KeyRow k{0, kCam, "20261005", 1, {1, 2, 3}, "abcd", 77};
  const int64_t id = idx_->insertKey(k);
  auto byDay = idx_->keyFor(kCam, "20261005");
  ASSERT_TRUE(byDay);
  EXPECT_EQ(byDay->id, id);
  EXPECT_EQ(byDay->wrapped, k.wrapped);
  EXPECT_EQ(byDay->kek_id, "abcd");
  EXPECT_TRUE(idx_->keyById(id));
  EXPECT_THROW(idx_->insertKey(k), std::runtime_error);  // UNIQUE(camera_id, day)
  idx_->deleteKey(id);
  EXPECT_FALSE(idx_->keyById(id));
}

TEST_F(RecIndexTest, SearchEventsFiltersTodAndCursor) {
  // UTC 시각 → KST(+540분) 현지 시각
  idx_->insertEvent(event("e1", kCam, "motion", 1, day_ + 30 * 60 * kSec));          // 00:30 → 09:30
  idx_->insertEvent(event("e2", kCam, "motion", 2, day_ + 3 * 3600 * kSec));         // 03:00 → 12:00
  idx_->insertEvent(event("e3", kCam2, "line", 3, day_ + 15 * 3600 * kSec));         // 15:00 → 00:00(다음날)
  idx_->insertEvent(event("e4", kCam, "tamper", 3, day_ + 23 * 3600 * kSec + 1800 * kSec));  // 23:30 → 08:30

  RecIndex::EventQuery q;
  q.tz_offset_min = 540;
  q.tod_from_s = 9 * 3600;
  q.tod_to_s = 13 * 3600;
  auto [r1, c1] = idx_->searchEvents(q);
  ASSERT_EQ(r1.size(), 2u);
  EXPECT_EQ(r1[0].id, "e2");  // 최신 먼저
  EXPECT_EQ(r1[1].id, "e1");
  EXPECT_TRUE(c1.empty());
  EXPECT_EQ(r1[0].data["n"], 1);

  // 자정을 넘는 시각대
  q.tod_from_s = 23 * 3600;
  q.tod_to_s = 1 * 3600;
  auto r2 = idx_->searchEvents(q).first;
  ASSERT_EQ(r2.size(), 1u);
  EXPECT_EQ(r2[0].id, "e3");

  // 같은 시각대라도 tz 없이(UTC) 보면 다르다
  q.tz_offset_min = 0;
  q.tod_from_s = 0;
  q.tod_to_s = 3600;
  auto r3 = idx_->searchEvents(q).first;
  ASSERT_EQ(r3.size(), 1u);
  EXPECT_EQ(r3[0].id, "e1");

  RecIndex::EventQuery f;
  f.cameras = {kCam};
  f.types = {"motion", "tamper"};
  f.min_severity = 2;
  auto r4 = idx_->searchEvents(f).first;
  ASSERT_EQ(r4.size(), 2u);
  EXPECT_EQ(r4[0].id, "e4");
  EXPECT_EQ(r4[1].id, "e2");

  EXPECT_TRUE(idx_->ackEvent("e2", "admin", day_ + 99));
  EXPECT_FALSE(idx_->ackEvent("nope", "admin", 1));
  f.acked = true;
  auto r5 = idx_->searchEvents(f).first;
  ASSERT_EQ(r5.size(), 1u);
  EXPECT_EQ(r5[0].acked_by, "admin");
  EXPECT_EQ(r5[0].acked_us, day_ + 99);
  f.acked = false;
  EXPECT_EQ(idx_->searchEvents(f).first.size(), 1u);

  RecIndex::EventQuery range;
  range.from_us = day_ + 3600 * kSec;
  range.to_us = day_ + 16 * 3600 * kSec;
  EXPECT_EQ(idx_->searchEvents(range).first.size(), 2u);

  auto marks = idx_->eventMarks(kCam, day_, day_ + 86400 * kSec);
  ASSERT_EQ(marks.size(), 3u);
  EXPECT_EQ(std::get<2>(marks[0]), "e1");
  EXPECT_EQ(std::get<1>(marks[2]), "tamper");
  EXPECT_EQ(std::get<3>(marks[2]), 3);
}

TEST_F(RecIndexTest, SearchEventsPagesWithCursor) {
  // 같은 시각이 섞여도 빠짐 · 겹침 없이 넘어간다.
  for (int i = 0; i < 10; ++i)
    idx_->insertEvent(event("ev" + std::to_string(i), kCam, "motion", 1, day_ + (i / 2) * kSec));
  RecIndex::EventQuery q;
  q.limit = 3;
  std::set<std::string> seen;
  std::vector<size_t> pages;
  int64_t last_ts = INT64_MAX;
  for (;;) {
    auto [rows, next] = idx_->searchEvents(q);
    pages.push_back(rows.size());
    for (const auto& e : rows) {
      EXPECT_TRUE(seen.insert(e.id).second) << e.id;
      EXPECT_LE(e.start_us, last_ts);
      last_ts = e.start_us;
    }
    if (next.empty()) break;
    q.cursor = next;
  }
  EXPECT_EQ(seen.size(), 10u);
  EXPECT_EQ(pages, (std::vector<size_t>{3, 3, 3, 1}));
  q.cursor = "garbage";
  EXPECT_THROW(idx_->searchEvents(q), std::invalid_argument);
}

TEST_F(RecIndexTest, CalendarUsesLocalDays) {
  // 10-05 01:00~02:00 UTC 녹화, 10-05 20:00 UTC 이벤트(KST 로는 10-06 05:00)
  idx_->addSegment(seg(1, day_ + 3600 * kSec, day_ + 7200 * kSec));
  idx_->insertEvent(event("a", kCam, "motion", 1, day_ + 20 * 3600 * kSec));
  idx_->insertEvent(event("b", kCam, "motion", 1, day_ + 3 * 3600 * kSec));
  idx_->insertEvent(event("c", kCam2, "motion", 1, day_ + 3 * 3600 * kSec));

  auto utc = idx_->calendar(kCam, 2026, 10, 0);
  EXPECT_EQ(utc.size(), 31u);
  EXPECT_EQ(utc["2026-10-05"], std::make_pair(true, 2));
  EXPECT_EQ(utc["2026-10-06"], std::make_pair(false, 0));
  EXPECT_EQ(utc["2026-10-04"], std::make_pair(false, 0));

  auto kst = idx_->calendar(kCam, 2026, 10, 540);
  EXPECT_EQ(kst["2026-10-05"], std::make_pair(true, 1));
  EXPECT_EQ(kst["2026-10-06"], std::make_pair(false, 1));

  // 미국 서부(−420분)면 10-05 01:00 UTC 녹화는 10-04 현지
  auto pdt = idx_->calendar(kCam, 2026, 10, -420);
  EXPECT_TRUE(pdt["2026-10-04"].first);
  EXPECT_FALSE(pdt["2026-10-05"].first);

  EXPECT_EQ(idx_->calendar(kCam, 2026, 2, 0).size(), 28u);
  EXPECT_THROW(idx_->calendar(kCam, 2026, 13, 0), std::invalid_argument);
}

}  // namespace
}  // namespace nvr::store::test
