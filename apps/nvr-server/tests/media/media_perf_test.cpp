// Media 서버 성능 기준 시험 — ctest 라벨 perf · RUN_SERIAL. 고정 상한을 단언하므로 다른 작업과 겹치면 흔들린다:
// 기본 검사(scripts/check.*)는 -LE perf 로 빼고, 야간 검사가 이 라벨만 단독으로 돌린다.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <vector>

#include "media_env.h"

using namespace mediatest;

namespace {

class MediaServerPerf : public MediaServerTest {};

}  // namespace

// 서버 내부 지연(허브 도착 → 소켓 송신)의 p99 가 100 ms 아래다. 목표는 p99 < 15 ms 이고, 회귀 경계는 넉넉히 둔다.
TEST_F(MediaServerPerf, LiveLatencyP99Under100ms) {
  const size_t n = 300;
  const auto times = collectLiveTimes(n);
  ASSERT_EQ(times.size(), n);
  std::vector<int64_t> lat;
  for (const auto& [rx, tx] : times) lat.push_back(tx - rx);
  std::sort(lat.begin(), lat.end());
  const int64_t p50 = lat[lat.size() / 2], p99 = lat[lat.size() * 99 / 100];
  const auto s = server_->liveLatency();
  RecordProperty("server_latency_p50_us", std::to_string(p50));
  RecordProperty("server_latency_p99_us", std::to_string(p99));
  std::printf("서버 내부 지연(허브 도착 → 소켓 송신): p50 %lld us, p99 %lld us, max %lld us (서버 집계 p99 %lld us)\n",
              static_cast<long long>(p50), static_cast<long long>(p99), static_cast<long long>(lat.back()),
              static_cast<long long>(s.p99_us));
  EXPECT_LT(p99, 100'000);
}
