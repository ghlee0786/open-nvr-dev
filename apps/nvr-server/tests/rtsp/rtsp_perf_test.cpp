// RtspClient 성능 기준 시험(시험 카메라 mediamtx + ffmpeg) — ctest 라벨 perf · RUN_SERIAL. 고정 상한을 단언하므로
// 다른 작업과 겹치면 흔들린다: 기본 검사(scripts/check.*)는 -LE perf 로 빼고, 야간 검사가 이 라벨만 단독으로 돌린다.
// 첫 프레임 · rx_us 가 채워지는지 같은 기능 판정은 rtsp_client_test.cpp 의 RtspClientCodec 이 본다.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <asio.hpp>

#include "nvrcore/nal.h"
#include "rtsp/rtsp_client.h"
#include "support/test_support.h"

using namespace nvr::server::rtsp;
using namespace std::chrono_literals;

namespace {

struct IoThread {
  asio::io_context io;
  asio::executor_work_guard<asio::io_context::executor_type> work = asio::make_work_guard(io);
  std::thread th{[this] { io.run(); }};
  ~IoThread() {
    work.reset();
    io.stop();
    th.join();
  }
};

}  // namespace

// 회귀 시험: AU 의 마지막 RTP 패킷 수신(rx_us) → 프레임 콜백까지의 지연. p99 가 5 ms 를 넘으면 실패.
class RtspClientPerf : public ::testing::TestWithParam<nvr::Codec> {};

TEST_P(RtspClientPerf, RxToCallbackP99Under5ms) {
  const nvr::Codec codec = GetParam();
  nvr::test::TestCameraOptions co;
  co.codec = codec;
  nvr::test::TestCamera cam(co);

  std::mutex mu;
  std::condition_variable cv;
  std::vector<int64_t> lat_us;
  bool first_key = false;
  std::optional<std::string> closed;
  IoThread io;
  RtspOptions o;
  o.url = cam.mainUrl();
  RtspClient client(io.io, o);
  client.on_shared_frame = [&](std::shared_ptr<const nvr::Frame> f, int64_t rx_us) {
    const int64_t now = monotonicUs();  // 콜백에 들어온 즉시
    std::lock_guard lk(mu);
    if (lat_us.empty()) first_key = f->key && nvr::nal::hasParamSets(codec, f->data);
    lat_us.push_back(now - rx_us);
    cv.notify_all();
  };
  client.on_closed = [&](const std::string& cls, const std::string& d) {
    std::lock_guard lk(mu);
    closed = cls + " " + d;
    cv.notify_all();
  };
  client.start();
  constexpr size_t kFrames = 120;  // 약 4초
  {
    std::unique_lock lk(mu);
    ASSERT_TRUE(cv.wait_for(lk, 45s, [&] { return closed || lat_us.size() >= kFrames; }));
    ASSERT_FALSE(closed) << *closed;
  }
  client.stop();

  std::lock_guard lk(mu);
  EXPECT_TRUE(first_key);
  std::vector<int64_t> v = lat_us;
  std::sort(v.begin(), v.end());
  auto pct = [&](double p) { return v[std::min(v.size() - 1, static_cast<size_t>(p * v.size()))]; };
  const int64_t p50 = pct(0.50), p95 = pct(0.95), p99 = pct(0.99), mx = v.back();
  std::printf("[지연] %s 마지막 RTP 수신 → 프레임 콜백: n=%zu p50=%lld p95=%lld p99=%lld max=%lld us\n",
              nvr::codecName(codec), v.size(), static_cast<long long>(p50), static_cast<long long>(p95),
              static_cast<long long>(p99), static_cast<long long>(mx));
  RecordProperty("rx_to_callback_p50_us", static_cast<int>(p50));
  RecordProperty("rx_to_callback_p99_us", static_cast<int>(p99));
  EXPECT_GE(v.front(), 0);
  EXPECT_LE(p99, 5000) << "p99 " << p99 << " us 가 5 ms 를 넘었다";
}

INSTANTIATE_TEST_SUITE_P(Codecs, RtspClientPerf, ::testing::Values(nvr::Codec::H264, nvr::Codec::H265),
                         [](const auto& info) { return std::string(nvr::codecName(info.param)); });
