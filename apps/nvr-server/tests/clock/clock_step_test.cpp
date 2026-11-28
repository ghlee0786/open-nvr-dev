// ClockMonitor 시각 도약(V4 clock.step) — 가짜 벽시계 · 단조 시계로 벽시계만 뛰게 해 on_step 을 본다.
#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <vector>

#include "clock/clock_monitor.h"

using namespace nvr::server::clock;

namespace {

constexpr int64_t kWall = 1'790'000'000'000'000;

class ClockStepTest : public ::testing::Test {
 protected:
  ClockStepTest() {
    ClockMonitorOptions o;
    o.wall_us = [this] { return wall_.load(); };
    o.mono_us = [this] { return mono_.load(); };
    mon_ = std::make_unique<ClockMonitor>(o);
    mon_->on_step = [this](const nlohmann::json& d) { steps_.push_back(d); };
  }
  void advance(int64_t us) {
    wall_ += us;
    mono_ += us;
  }

  std::atomic<int64_t> wall_{kWall}, mono_{5'000'000};
  std::unique_ptr<ClockMonitor> mon_;
  std::vector<nlohmann::json> steps_;
};

TEST_F(ClockStepTest, ReportsWallClockJumpsBeyondThreshold) {
  EXPECT_FALSE(mon_->checkStep());  // 첫 호출은 기준만
  advance(1'000'000);
  wall_ += 900'000;  // 문턱(1초) 안의 흔들림은 도약이 아니다
  EXPECT_FALSE(mon_->checkStep());
  advance(1'000'000);
  wall_ -= 3'600'000'000;  // 누가 시계를 1시간 되돌렸다
  EXPECT_TRUE(mon_->checkStep());
  ASSERT_EQ(steps_.size(), 1u);
  const int64_t after = wall_.load();
  EXPECT_EQ(steps_[0]["after_us"], after);
  EXPECT_EQ(steps_[0]["before_us"], after + 3'600'000'000);
  EXPECT_EQ(steps_[0]["offset_ms"], -3'600'000);
  // 새 기준에서 다시 잰다 — 그대로 흐르면 도약이 아니다.
  advance(1'000'000);
  EXPECT_FALSE(mon_->checkStep());
  wall_ += 5'000'000;  // 앞으로 5초
  EXPECT_TRUE(mon_->checkStep());
  ASSERT_EQ(steps_.size(), 2u);
  EXPECT_EQ(steps_[1]["offset_ms"], 5000);
}

}  // namespace

// 리뷰 fcc9 MINOR 1(총괄) — 되돌릴 수 없는 보존(기간 만료 삭제 · DEK 파기)은 시계를 믿을 수 있을 때만: 도약을 본 뒤 24시간(단조
// 시계)은 trustedForExpiry() 가 false. 시계가 1년 앞으로 뛰어도 그날 녹화 · 키를 지우지 않게.
TEST_F(ClockStepTest, ExpiryIsNotTrustedForADayAfterAJump) {
  EXPECT_FALSE(mon_->checkStep());
  EXPECT_TRUE(mon_->trustedForExpiry());
  advance(1'000'000);
  wall_ += 365LL * 86'400'000'000;  // 시계가 1년 앞으로
  EXPECT_TRUE(mon_->checkStep());
  EXPECT_FALSE(mon_->trustedForExpiry());
  advance(23LL * 3'600'000'000);
  EXPECT_FALSE(mon_->checkStep());
  EXPECT_FALSE(mon_->trustedForExpiry());
  advance(2LL * 3'600'000'000);
  EXPECT_FALSE(mon_->checkStep());
  EXPECT_TRUE(mon_->trustedForExpiry());
}
