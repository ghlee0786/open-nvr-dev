// 노드 부하(U-019 S14b · PRD R7.9 cluster/status): CPU 사용률 · 카메라 수신 · 녹화 쓰기를 앞 표본과의 차이로 초당 값으로 낸다.
#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include "app/node_load.h"

using namespace nvr::server::app;
using nlohmann::json;

namespace {

struct Fake {
  int64_t now_us = 1'000'000'000, rx = 0, written = 0;
  CpuTimes cpu{0, 0};
  NodeLoadMeter meter() {
    return NodeLoadMeter([this] { return rx; }, [this] { return written; }, [this] { return cpu; },
                         [this] { return now_us; });
  }
};

}  // namespace

TEST(NodeLoad, RatesFromDifferenceWithPreviousSample) {
  Fake f;
  auto m = f.meter();
  EXPECT_EQ(m.sample(), json::object());  // 첫 표본은 기준만 — 값 없음

  f.now_us += 2'000'000;    // 2초
  f.rx += 2'500'000;        // 10 Mbit/s
  f.written += 3'000'000;   // 1.5 MB/s
  f.cpu = {60, 200};        // idle 60 · 전체 200 → 70%
  const json s = m.sample();
  EXPECT_DOUBLE_EQ(s["rx_mbps"].get<double>(), 10.0);
  EXPECT_DOUBLE_EQ(s["write_mbs"].get<double>(), 1.5);
  EXPECT_DOUBLE_EQ(s["cpu_pct"].get<double>(), 70.0);
}

TEST(NodeLoad, CallsWithinOneSecondReuseLastValues) {
  Fake f;
  auto m = f.meter();
  m.sample();
  f.now_us += 1'000'000;
  f.rx += 125'000;  // 1 Mbit/s
  f.cpu = {50, 100};
  const json first = m.sample();
  EXPECT_DOUBLE_EQ(first["rx_mbps"].get<double>(), 1.0);
  // 하트비트 · status 가 1초 안에 여러 번 불러도 간격이 짧아 값이 튀지 않게 앞 값을 준다
  f.now_us += 100'000;
  f.rx += 1'000'000;
  EXPECT_EQ(m.sample(), first);
}

TEST(NodeLoad, CounterGoingBackwardsGivesZeroNotNegative) {
  Fake f;
  auto m = f.meter();
  f.rx = 5'000'000;
  f.cpu = {10, 100};
  m.sample();
  f.now_us += 1'000'000;
  f.rx = 0;          // 계수기가 다시 시작(수집 관리자 재시작)
  f.cpu = {5, 50};   // 표본이 뒤로 — 쓸 수 없다
  const json s = m.sample();
  EXPECT_DOUBLE_EQ(s["rx_mbps"].get<double>(), 0.0);
  EXPECT_FALSE(s.contains("cpu_pct"));
}

TEST(NodeLoad, SystemCpuTimesMove) {
  const CpuTimes a = systemCpuTimes();
  EXPECT_GT(a.total, 0u);
  EXPECT_LE(a.idle, a.total);
}
