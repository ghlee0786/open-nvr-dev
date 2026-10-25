// 카메라 세션 예산(PRD R20.2) — 사다리의 한도 출처 · 단계 선택. 사다리 자체(단계 순서 · stream 번호)는
// tests/media/media_server_test.cpp 의 StreamLadder 가 본다.
#include <gtest/gtest.h>

#include "live/ladder.h"

using namespace nvr::server;
namespace dto = nvr::dto;

namespace {

// p0 1080p(녹화, stream 0) · p1 720p(stream 3) · p2 360p(라이브, stream 1) · p3 180p(stream 5)
dto::Camera camera() {
  dto::Camera c;
  c.id = "c";
  c.media_profiles = {{"p0", "main", "h264", 1920, 1080, 30, 4000},
                      {"p1", "mid", "h265", 1280, 720, 30, 2000},
                      {"p2", "sub", "h264", 640, 360, 15, 500},
                      {"p3", "tiny", "h264", 320, 180, 10, 150}};
  c.record_profile = "p0";
  c.live_profile = "p2";
  return c;
}

}  // namespace

// 관리자 값 → 실측(rtsp_cache.observed_max_sessions) → 3. capabilities.max_sessions 는 있어도 읽지 않는다.
TEST(SessionBudget, MaxSessionsPrecedence) {
  auto c = camera();
  EXPECT_EQ(live::effectiveMaxSessions(c), 3);
  c.capabilities = {{"max_sessions", 8}};
  EXPECT_EQ(live::effectiveMaxSessions(c), 3);
  EXPECT_EQ(live::ladderOf(c).max_sessions, 3);
  c.rtsp_cache = {{"observed_max_sessions", 2}, {"record", {{"sdp", "v=0"}}}};
  EXPECT_EQ(live::effectiveMaxSessions(c), 2);
  c.max_sessions = 5;
  EXPECT_EQ(live::effectiveMaxSessions(c), 5);  // 관리자 값이 실측보다 앞선다
  EXPECT_EQ(live::ladderOf(c).max_sessions, 5);
  c.max_sessions.reset();
  c.rtsp_cache["observed_max_sessions"] = 0;  // 쓸 수 없는 값은 건너뛴다
  EXPECT_EQ(live::effectiveMaxSessions(c), 3);
}

// used = 녹화 채널 1 + 전이 예비 1 + 피어 세션 + 열린 라이브 단계. 넘으면 새 세션 대신 열린 단계(녹화 채널 팬아웃 포함)
// 가운데 높이가 가장 가까운 것을 준다.
TEST(SessionBudget, PickStepCountsFixedReserveAndPeers) {
  auto c = camera();
  auto l = live::ladderOf(c);  // 한도 3: 녹화 1 + 예비 1 → 라이브 단계 하나
  EXPECT_EQ(l.fixed_sessions, 1);
  EXPECT_EQ(live::pickStep(l, 300, {})->profile, "p2");
  EXPECT_EQ(live::pickStep(l, 300, {1})->profile, "p2");     // 이미 열린 단계는 그대로
  // p1 을 열면 4 — 열린 p2(360) · p0(1080) 이 720 에서 똑같이 떨어져 있으면 큰 쪽(녹화 채널 팬아웃)
  EXPECT_EQ(live::pickStep(l, 700, {1})->profile, "p0");
  EXPECT_EQ(live::pickStep(l, 100, {1})->profile, "p2");     // p3 대신 열린 p2
  EXPECT_EQ(live::pickStep(l, 1000, {1, 0})->profile, "p0");  // 녹화 채널은 세션을 더 쓰지 않는다

  // 피어가 이 카메라에 세션 1개(이중 녹화 등)를 열고 있으면 라이브 단계도 열 수 없다.
  l = live::ladderOf(c, 1);
  EXPECT_EQ(l.peer_sessions, 1);
  EXPECT_EQ(live::pickStep(l, 300, {})->profile, "p0");

  // 실측 한도 2: 녹화 1 + 예비 1 로 다 찼다 — 라이브는 녹화 채널 팬아웃.
  c.rtsp_cache = {{"observed_max_sessions", 2}};
  EXPECT_EQ(live::pickStep(live::ladderOf(c), 300, {})->profile, "p0");
  // 관리자 한도 4 는 라이브 단계 둘.
  c.max_sessions = 4;
  l = live::ladderOf(c);
  EXPECT_EQ(live::pickStep(l, 100, {})->profile, "p3");
  EXPECT_EQ(live::pickStep(l, 300, {5})->profile, "p2");
  // 셋째는 열지 않는다 — 열린 p0 · p2 가 720 에서 똑같이 떨어져 있으면 큰 쪽(녹화 채널 팬아웃)
  EXPECT_EQ(live::pickStep(l, 700, {5, 1})->profile, "p0");

  // 녹화하지 않는 카메라는 녹화 채널이 고정 사용이 아니다. stream 0 을 라이브로 보고 있으면 그것도 센다.
  c.max_sessions.reset();
  c.rtsp_cache = nullptr;
  c.recording.mode = "off";
  l = live::ladderOf(c);
  EXPECT_EQ(l.fixed_sessions, 0);
  EXPECT_EQ(live::pickStep(l, 100, {1})->profile, "p3");     // 0 + 예비 1 + p2 + p3 = 3
  EXPECT_EQ(live::pickStep(l, 100, {1, 0})->profile, "p2");  // stream 0 도 열려 있으면 4 — 열린 것 중 가까운 p2
}
