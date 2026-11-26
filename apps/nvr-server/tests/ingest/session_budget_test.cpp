// 카메라 세션 예산(PRD R20.2) 한도 · 설정 검사 단위 시험 — 한도는 관리자 값 → 실측 → 3, 이중 녹화는 전이 예비 1 을 남긴다.
#include <gtest/gtest.h>

#include "ingest/session_budget.h"

using nvr::dto::Camera;
using namespace nvr::server::ingest;

TEST(SessionBudget, LimitIsAdminThenObservedThenThree) {
  Camera c;
  EXPECT_EQ(effectiveMaxSessions(c), 3);
  c.capabilities = {{"max_sessions", 8}, {"encoder_instances", 8}};  // 세션 수가 아니다
  EXPECT_EQ(effectiveMaxSessions(c), 3);
  c.rtsp_cache = {{"observed_max_sessions", 2}};
  EXPECT_EQ(effectiveMaxSessions(c), 2);
  c.max_sessions = 5;
  EXPECT_EQ(effectiveMaxSessions(c), 5);
  // 틀린 실측 값은 버리고 기본으로
  c.max_sessions.reset();
  for (const auto& bad : {nlohmann::json("2"), nlohmann::json(0), nlohmann::json(-1), nlohmann::json(2.5), nlohmann::json(nullptr)}) {
    c.rtsp_cache = {{"observed_max_sessions", bad}};
    EXPECT_EQ(effectiveMaxSessions(c), 3) << bad.dump();
  }
}

TEST(SessionBudget, TurningOnDualRecordNeedsMainDualAndReserve) {
  Camera before, after;
  after.recording.dual_record = true;
  EXPECT_FALSE(checkSessionBudget(before, after));  // 3 ≤ 3
  after.rtsp_cache = {{"observed_max_sessions", 2}};
  const auto over = checkSessionBudget(before, after);
  ASSERT_TRUE(over);
  EXPECT_EQ(over->max_sessions, 2);
  EXPECT_EQ(over->needed, 3);
  after.recording.mode = "off";  // 녹화(주) 없음 → 2 ≤ 2
  EXPECT_FALSE(checkSessionBudget(before, after));
  after.recording.mode = "continuous";
  after.recording.dual_record = false;  // 끄는 · 안 켜는 저장은 보지 않는다
  EXPECT_FALSE(checkSessionBudget(before, after));
}

TEST(SessionBudget, AlreadyOnIsCheckedOnlyWhenAdminLimitChanges) {
  Camera before;
  before.recording.dual_record = true;
  before.rtsp_cache = {{"observed_max_sessions", 2}};  // 켠 뒤 실측이 내려가 이미 넘침
  Camera after = before;
  after.name = "새 이름";
  after.recording.retention_days = 7;
  EXPECT_FALSE(checkSessionBudget(before, after));  // 다른 고침은 막지 않는다
  after.max_sessions = 2;
  ASSERT_TRUE(checkSessionBudget(before, after));  // 관리자 한도를 넘치게 정하면 409
  after.max_sessions = 3;
  EXPECT_FALSE(checkSessionBudget(before, after));
}

// 켜진 채 녹화 off → continuous 는 쓰는 세션이 2 → 3 으로 는다 — 켜는 저장과 같이 잰다(리뷰 b444 F1)
TEST(SessionBudget, AlreadyOnButMoreSessionsIsChecked) {
  Camera before;
  before.recording.dual_record = true;
  before.recording.mode = "off";
  before.rtsp_cache = {{"observed_max_sessions", 2}};
  Camera after = before;
  after.recording.mode = "continuous";
  const auto over = checkSessionBudget(before, after);
  ASSERT_TRUE(over);
  EXPECT_EQ(over->needed, 3);
  EXPECT_EQ(over->max_sessions, 2);
  // 줄이는 쪽(continuous → off)은 막지 않는다
  EXPECT_FALSE(checkSessionBudget(after, before));
}
