#include <gtest/gtest.h>

#include <chrono>
#include <thread>

#include "nvrcore/time.h"

using namespace nvr;
using namespace std::chrono;

// 서버 내부 지연(PRD R13.3.1 · R18.4)은 steady_clock 으로 잰다 — 벽시계를 바꿔도 값이 뒤로 가거나 튀지 않는다.
TEST(Time, MonotonicUsIsSteadyClock) {
  const auto us = [](steady_clock::time_point t) { return duration_cast<microseconds>(t.time_since_epoch()).count(); };
  const int64_t a = us(steady_clock::now());
  const int64_t m = monotonicUs();
  const int64_t b = us(steady_clock::now());
  EXPECT_LE(a, m);
  EXPECT_LE(m, b);
}

TEST(Time, MonotonicUsNeverGoesBackAndAdvancesWithSleep) {
  int64_t prev = monotonicUs();
  for (int i = 0; i < 10000; ++i) {
    const int64_t now = monotonicUs();
    ASSERT_GE(now, prev);
    prev = now;
  }
  const int64_t before = monotonicUs();
  std::this_thread::sleep_for(20ms);
  EXPECT_GE(monotonicUs() - before, 15'000);
}
