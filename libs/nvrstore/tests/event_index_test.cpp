// events.db: 이벤트 검색(tod · 커서) · 확인 · 타임라인 깃발 · 달력 이벤트 수 · 다시 열기.
#include <set>

#include "nvrcore/time.h"
#include "nvrstore/event_index.h"
#include "test_util.h"

namespace nvr::store::test {
namespace {

constexpr int64_t kSec = 1'000'000;
const std::string kCam = "0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10";
const std::string kCam2 = "7e0d9a44-63f2-4b1e-8d1c-2a9b7c6d5e4f";

class EventIndexTest : public StoreTest {
 protected:
  void SetUp() override {
    StoreTest::SetUp();
    ev_ = EventIndex::open(tmp_.path() / "db" / "events.db");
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

  std::unique_ptr<EventIndex> ev_;
  const int64_t day_ = nvr::dayStartUs("20261005");
};

TEST_F(EventIndexTest, SearchFiltersTodAndAck) {
  // UTC 시각 → KST(+540분) 현지 시각
  ev_->insert(event("e1", kCam, "motion", 1, day_ + 30 * 60 * kSec));                // 00:30 → 09:30
  ev_->insert(event("e2", kCam, "motion", 2, day_ + 3 * 3600 * kSec));               // 03:00 → 12:00
  ev_->insert(event("e3", kCam2, "line", 3, day_ + 15 * 3600 * kSec));               // 15:00 → 00:00(다음날)
  ev_->insert(event("e4", kCam, "tamper", 3, day_ + 23 * 3600 * kSec + 1800 * kSec));  // 23:30 → 08:30

  EventIndex::Query q;
  q.tz_offset_min = 540;
  q.tod_from_s = 9 * 3600;
  q.tod_to_s = 13 * 3600;
  auto [r1, c1] = ev_->search(q);
  ASSERT_EQ(r1.size(), 2u);
  EXPECT_EQ(r1[0].id, "e2");  // 최신 먼저
  EXPECT_EQ(r1[1].id, "e1");
  EXPECT_TRUE(c1.empty());
  EXPECT_EQ(r1[0].data["n"], 1);

  // 자정을 넘는 시각대
  q.tod_from_s = 23 * 3600;
  q.tod_to_s = 1 * 3600;
  auto r2 = ev_->search(q).first;
  ASSERT_EQ(r2.size(), 1u);
  EXPECT_EQ(r2[0].id, "e3");

  // 같은 시각대라도 tz 없이(UTC) 보면 다르다
  q.tz_offset_min = 0;
  q.tod_from_s = 0;
  q.tod_to_s = 3600;
  auto r3 = ev_->search(q).first;
  ASSERT_EQ(r3.size(), 1u);
  EXPECT_EQ(r3[0].id, "e1");

  EventIndex::Query f;
  f.cameras = {kCam};
  f.types = {"motion", "tamper"};
  f.min_severity = 2;
  auto r4 = ev_->search(f).first;
  ASSERT_EQ(r4.size(), 2u);
  EXPECT_EQ(r4[0].id, "e4");
  EXPECT_EQ(r4[1].id, "e2");

  EXPECT_TRUE(ev_->ack("e2", "admin", day_ + 99));
  EXPECT_FALSE(ev_->ack("nope", "admin", 1));
  f.acked = true;
  auto r5 = ev_->search(f).first;
  ASSERT_EQ(r5.size(), 1u);
  EXPECT_EQ(r5[0].acked_by, "admin");
  EXPECT_EQ(r5[0].acked_us, day_ + 99);
  f.acked = false;
  EXPECT_EQ(ev_->search(f).first.size(), 1u);

  EventIndex::Query range;
  range.from_us = day_ + 3600 * kSec;
  range.to_us = day_ + 16 * 3600 * kSec;
  EXPECT_EQ(ev_->search(range).first.size(), 2u);

  auto marks = ev_->marks(kCam, day_, day_ + 86400 * kSec);
  ASSERT_EQ(marks.size(), 3u);
  EXPECT_EQ(std::get<2>(marks[0]), "e1");
  EXPECT_EQ(std::get<1>(marks[2]), "tamper");
  EXPECT_EQ(std::get<3>(marks[2]), 3);

  auto one = ev_->byId("e3");
  ASSERT_TRUE(one);
  EXPECT_EQ(one->camera_id, kCam2);
  EXPECT_FALSE(ev_->byId("nope"));
  auto cams = ev_->cameras();
  EXPECT_EQ(std::set<std::string>(cams.begin(), cams.end()), (std::set<std::string>{kCam, kCam2}));
}

TEST_F(EventIndexTest, SearchPagesWithCursor) {
  // 같은 시각이 섞여도 빠짐 · 겹침 없이 넘어간다.
  for (int i = 0; i < 10; ++i) ev_->insert(event("ev" + std::to_string(i), kCam, "motion", 1, day_ + (i / 2) * kSec));
  EventIndex::Query q;
  q.limit = 3;
  std::set<std::string> seen;
  std::vector<size_t> pages;
  int64_t last_ts = INT64_MAX;
  for (;;) {
    auto [rows, next] = ev_->search(q);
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
  EXPECT_THROW(ev_->search(q), std::invalid_argument);
}

TEST_F(EventIndexTest, CalendarCountsLocalDaysAndSurvivesReopen) {
  // 10-05 20:00 UTC 이벤트는 KST 로 10-06 05:00
  ev_->insert(event("a", kCam, "motion", 1, day_ + 20 * 3600 * kSec));
  ev_->insert(event("b", kCam, "motion", 1, day_ + 3 * 3600 * kSec));
  ev_->insert(event("c", kCam2, "motion", 1, day_ + 3 * 3600 * kSec));

  auto utc = ev_->calendar(kCam, 2026, 10, 0);
  EXPECT_EQ(utc.size(), 31u);
  EXPECT_EQ(utc["2026-10-05"], 2);
  EXPECT_EQ(utc["2026-10-06"], 0);
  auto kst = ev_->calendar(kCam, 2026, 10, 540);
  EXPECT_EQ(kst["2026-10-05"], 1);
  EXPECT_EQ(kst["2026-10-06"], 1);
  EXPECT_THROW(ev_->calendar(kCam, 2026, 13, 0), std::invalid_argument);

  ev_.reset();
  ev_ = EventIndex::open(tmp_.path() / "db" / "events.db");
  EXPECT_EQ(ev_->calendar(kCam, 2026, 10, 0)["2026-10-05"], 2);
}

// U-021: 저장할 때마다 알림 콜백(서버가 SSE event 로 낸다) — 저장이 끝난 뒤 부르고, 떼면 부르지 않는다.
TEST_F(EventIndexTest, InsertListenerSeesStoredEventsUntilRemoved) {
  std::vector<std::string> seen;
  ev_->setInsertListener([&](const nvr::dto::Event& e) {
    seen.push_back(e.id);
    EXPECT_TRUE(ev_->byId(e.id).has_value());  // 콜백 때 이미 저장돼 있다(잠금 밖이라 읽을 수 있다)
  });
  ev_->insert(event("e1", kCam, "motion", 1, day_));
  ev_->insert(event("e2", kCam, "camera.online", 1, day_ + kSec));
  ev_->setInsertListener({});
  ev_->insert(event("e3", kCam, "motion", 1, day_ + 2 * kSec));
  EXPECT_EQ(seen, (std::vector<std::string>{"e1", "e2"}));
}

// U-046 minor-backlog 477 ①(총괄 15:33): 처음 확인될 때 한 번 확인 콜백(서버가 SSE event_acked 로 낸다 — 다른 운영자 화면의
// T3 미확인 표시를 푼다). 이미 확인된 것을 다시 확인하거나 없는 id 면 부르지 않는다. 콜백 때 이미 저장돼 있다.
TEST_F(EventIndexTest, AckListenerFiresOnFirstAckOnly) {
  ev_->insert(event("e1", kCam, "motion", 2, day_));
  ev_->insert(event("e2", "", "system.clock_unsynced", 2, day_ + kSec));
  std::vector<nvr::dto::Event> seen;
  ev_->setAckListener([&](const nvr::dto::Event& e) {
    seen.push_back(e);
    EXPECT_EQ(ev_->byId(e.id)->acked_us, e.acked_us);  // 잠금 밖 · 저장 뒤
  });
  EXPECT_TRUE(ev_->ack("e1", "kim", day_ + 10 * kSec, "현장 확인"));
  ASSERT_EQ(seen.size(), 1u);
  EXPECT_EQ(seen[0].id, "e1");
  EXPECT_EQ(seen[0].camera_id, kCam);
  EXPECT_EQ(seen[0].acked_by, "kim");
  EXPECT_EQ(seen[0].acked_us, day_ + 10 * kSec);
  EXPECT_TRUE(ev_->ack("e1", "lee", day_ + 20 * kSec));  // 재확인 — 저장은 하되 알리지 않는다
  EXPECT_FALSE(ev_->ack("nope", "kim", day_));
  EXPECT_EQ(seen.size(), 1u);
  EXPECT_TRUE(ev_->ack("e2", "kim", day_ + 30 * kSec));  // 카메라 없는 시스템 이벤트도 처음이면 알린다
  ASSERT_EQ(seen.size(), 2u);
  EXPECT_EQ(seen[1].id, "e2");
  EXPECT_EQ(seen[1].camera_id, "");
  ev_->setAckListener({});
  ev_->insert(event("e3", kCam, "motion", 2, day_ + 2 * kSec));
  EXPECT_TRUE(ev_->ack("e3", "kim", day_ + 40 * kSec));
  EXPECT_EQ(seen.size(), 2u);
}

}  // namespace
}  // namespace nvr::store::test
