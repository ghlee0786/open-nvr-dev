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

// PRD R18.4 회귀 — 따뜻한 라이브 시작(OPEN_LIVE 송신 → 첫 표시용 FRAME 수신, 같은 PC 의 시험 클라이언트 시계) p95 < 300 ms.
// 채널은 열려 있고 GOP 캐시가 있다(허브에 5 ms 마다 프레임, GOP 150 ms). 디코딩 · 표시는 클라이언트 몫이라 여기 없다.
TEST_F(MediaServerPerf, WarmLiveStartP95Under300ms) {
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});  // 채널을 열어 둔다
  ASSERT_TRUE(waitUntil([&] { return ctl_.acq(kCamA, 1) == 1; }));
  std::atomic<bool> stop{false};
  std::thread feeder([&] {
    for (int i = 0; !stop; ++i) {
      hub_->onFrame(kCamA, 1, liveFrame(i));
      std::this_thread::sleep_for(5ms);
    }
  });
  std::this_thread::sleep_for(300ms);  // GOP 캐시가 찬다
  std::vector<int64_t> ms;
  for (uint32_t sid = 2; sid < 42; ++sid) {
    c.keepAlive();
    const auto t0 = std::chrono::steady_clock::now();
    c.send(proto::MsgType::OpenLive, {{"stream_id", sid}, {"camera", kCamA}, {"stream", "sub"}});
    auto f = c.next(
        [sid](const proto::Message& m) {
          if (m.header.type != proto::MsgType::Frame || m.header.stream_id != sid) return false;
          auto d = proto::decodeFrame(m.header, m.payload);
          return d && !(d->first.frame_flags & proto::kFrameCatchUp);
        },
        5s);
    if (!f) break;
    ms.push_back(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
    c.send(proto::MsgType::Close, {{"stream_id", sid}});
  }
  stop = true;
  feeder.join();
  ASSERT_EQ(ms.size(), 40u);
  std::sort(ms.begin(), ms.end());
  const int64_t p50 = ms[ms.size() / 2], p95 = ms[ms.size() * 95 / 100];
  const auto s = server_->liveStart(kCamA);
  RecordProperty("warm_live_start_p50_us", std::to_string(p50));
  RecordProperty("warm_live_start_p95_us", std::to_string(p95));
  std::printf("따뜻한 라이브 시작(OPEN_LIVE → 첫 표시 FRAME): p50 %lld us, p95 %lld us (서버 구간 p95 %lld us, 표본 %zu)\n",
              static_cast<long long>(p50), static_cast<long long>(p95), static_cast<long long>(s.warm.p95_us), s.warm.count);
  EXPECT_GE(s.warm.count, 40u);
  EXPECT_LT(p95, 300'000);
}
