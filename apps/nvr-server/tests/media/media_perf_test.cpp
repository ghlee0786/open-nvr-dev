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

// prefetch 해 둔 라이브에 CONTROL{play} 를 보내고 첫 FRAME 을 받기까지(시험 클라이언트 시계)의 p95 가 100 ms 아래다.
TEST_F(MediaServerPerf, PrefetchPlayFirstFrameP95Under100ms) {
  feedGop(kCamA, 1);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  constexpr uint32_t kStreams = 20;
  for (uint32_t sid = 1; sid <= kStreams; ++sid) {
    c.send(proto::MsgType::OpenLive, {{"stream_id", sid}, {"camera", kCamA}, {"stream", "sub"}, {"prefetch", true}});
    ASSERT_TRUE(c.next([sid](const proto::Message& m) {
      return m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == sid;
    }));
  }
  std::vector<int64_t> ms;
  for (uint32_t sid = 1; sid <= kStreams; ++sid) {
    const auto t0 = std::chrono::steady_clock::now();
    c.send(proto::MsgType::Control, {{"stream_id", sid}, {"op", "play"}});
    ASSERT_TRUE(c.next([sid](const proto::Message& m) {
      return m.header.type == proto::MsgType::Frame && m.header.stream_id == sid;
    }));
    ms.push_back(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
  }
  std::sort(ms.begin(), ms.end());
  const int64_t p95 = ms[ms.size() * 95 / 100];
  RecordProperty("prefetch_play_p95_ms", std::to_string(p95));
  std::printf("prefetch → play → 첫 FRAME: p95 %lld ms, max %lld ms\n", static_cast<long long>(p95),
              static_cast<long long>(ms.back()));
  EXPECT_LT(p95, 100);
}
