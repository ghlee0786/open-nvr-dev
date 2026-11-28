#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include "live/live_hub.h"
#include "nvrcore/time.h"
#include "support/test_support.h"

using namespace nvr::server;
using namespace std::chrono_literals;

namespace {

using live::LiveHub;

constexpr int64_t kFrameUs = 1'000'000 / 30;

struct FakeControl : ILiveChannelControl {
  void acquireLive(const std::string& cam, int stream) override {
    std::lock_guard lk(mu);
    ++acquired[{cam, stream}];
  }
  void releaseLive(const std::string& cam, int stream) override {
    std::lock_guard lk(mu);
    ++released[{cam, stream}];
  }
  int acq(const std::string& cam, int stream) {
    std::lock_guard lk(mu);
    return acquired[{cam, stream}];
  }
  int rel(const std::string& cam, int stream) {
    std::lock_guard lk(mu);
    return released[{cam, stream}];
  }
  std::mutex mu;
  std::map<std::pair<std::string, int>, int> acquired, released;
};

// 시작 코드 + NAL 헤더만 맞춘 가짜 H.264 AU. 30 프레임마다 IDR.
std::shared_ptr<const nvr::Frame> frame(int i) {
  auto f = std::make_shared<nvr::Frame>();
  f->ts_us = i * kFrameUs;
  f->key = i % 30 == 0;
  f->codec = nvr::Codec::H264;
  f->data = {0, 0, 0, 1, static_cast<uint8_t>(f->key ? 0x65 : 0x41), static_cast<uint8_t>(i & 0xff), 1, 2, 3};
  return f;
}

// 받은 프레임 번호(ts 로 되돌린 i)를 모은다.
struct Collector {
  std::vector<int> got;
  std::vector<bool> params;
  std::mutex mu;
  LiveHub::Consumer consumer(std::function<bool(int)> hook = {}) {
    return [this, hook](const nvr::StreamParams* p, std::shared_ptr<const nvr::Frame> f) {
      const int i = static_cast<int>(f->ts_us / kFrameUs);
      {
        std::lock_guard lk(mu);
        got.push_back(i);
        params.push_back(p != nullptr);
      }
      return hook ? hook(i) : true;
    };
  }
  std::vector<int> snapshot() {
    std::lock_guard lk(mu);
    return got;
  }
  bool waitCount(size_t n, std::chrono::milliseconds timeout = 30s) {
    return nvr::test::waitUntil([&] { return snapshot().size() >= n; }, timeout);
  }
};

}  // namespace

TEST(LiveHub, LateSubscriberStartsWithCachedKeyframe) {
  FakeControl ctl;
  LiveHub hub(ctl);
  nvr::StreamParams params;
  params.codec = nvr::Codec::H264;
  params.width = 640;
  params.height = 360;
  hub.onStreamInfo("cam", 1, params);

  Collector early;
  const auto e = hub.subscribe("cam", 1, early.consumer());
  for (int i = 0; i < 45; ++i) hub.onFrame("cam", 1, frame(i));  // GOP 0..29, 30..44

  Collector late;
  const auto l = hub.subscribe("cam", 1, late.consumer());
  ASSERT_TRUE(late.waitCount(15));  // 캐시된 GOP(30..44)를 곧바로 받는다
  for (int i = 45; i < 50; ++i) hub.onFrame("cam", 1, frame(i));
  ASSERT_TRUE(late.waitCount(20));
  ASSERT_TRUE(early.waitCount(50));
  hub.unsubscribe(e);
  hub.unsubscribe(l);

  auto got = late.snapshot();
  ASSERT_EQ(got.size(), 20u);
  EXPECT_EQ(got.front(), 30);  // 첫 프레임이 key
  for (size_t k = 0; k < got.size(); ++k) EXPECT_EQ(got[k], 30 + static_cast<int>(k));
  EXPECT_TRUE(late.params.front());  // 첫 전달에 StreamParams 를 함께 준다
  EXPECT_FALSE(late.params.back());
  EXPECT_EQ(early.snapshot().front(), 0);
}

TEST(LiveHub, SubscriberBeforeAnyKeyWaitsForKeyframe) {
  FakeControl ctl;
  LiveHub hub(ctl);
  for (int i = 1; i < 10; ++i) hub.onFrame("cam", 1, frame(i));  // key 없는 꼬리
  Collector c;
  const auto id = hub.subscribe("cam", 1, c.consumer());
  for (int i = 10; i < 35; ++i) hub.onFrame("cam", 1, frame(i));
  ASSERT_TRUE(c.waitCount(5));
  hub.unsubscribe(id);
  EXPECT_EQ(c.snapshot().front(), 30);
}

TEST(LiveHub, SlowConsumerSkipsToNextIdrWithoutAffectingOthers) {
  FakeControl ctl;
  LiveHub hub(ctl);
  Collector fast, slow, refusing;
  const auto f = hub.subscribe("cam", 1, fast.consumer());
  // 프레임 40 에서 1.5초 멈춘다 — 1초 넘게 밀렸으므로 다음 IDR 까지 건너뛰어야 한다.
  const auto s = hub.subscribe("cam", 1, slow.consumer([](int i) {
    if (i == 40) std::this_thread::sleep_for(1500ms);
    return true;
  }));
  // 프레임 50 에서 false(송신 큐 가득) — 다음 IDR(60) 까지 건너뛴다.
  const auto r = hub.subscribe("cam", 1, refusing.consumer([](int i) { return i != 50; }));

  const int total = 30 * 4;
  for (int i = 0; i < total; ++i) {
    hub.onFrame("cam", 1, frame(i));
    std::this_thread::sleep_for(std::chrono::microseconds(kFrameUs));
  }
  ASSERT_TRUE(fast.waitCount(total));
  // 아래 단언이 볼 "40 다음" · "50 다음" 프레임이 실제로 올 때까지 기다린다(부하로 구독 스레드가 늦을 수 있다).
  auto after = [](Collector& c, int i) {
    auto v = c.snapshot();
    auto it = std::find(v.begin(), v.end(), i);
    return it != v.end() && it + 1 != v.end();
  };
  EXPECT_TRUE(nvr::test::waitUntil([&] { return after(slow, 40) && after(refusing, 50); }));
  hub.unsubscribe(f);
  hub.unsubscribe(s);
  hub.unsubscribe(r);

  // 빠른 소비자는 하나도 빠짐없이 차례대로 받는다.
  auto all = fast.snapshot();
  ASSERT_EQ(all.size(), static_cast<size_t>(total));
  for (int i = 0; i < total; ++i) EXPECT_EQ(all[static_cast<size_t>(i)], i);

  // 느린 소비자: 40 다음은 건너뛰고 key 로 이어진다.
  auto sl = slow.snapshot();
  auto it = std::find(sl.begin(), sl.end(), 40);
  ASSERT_NE(it, sl.end());
  ASSERT_NE(it + 1, sl.end());
  EXPECT_GT(*(it + 1), 41);
  EXPECT_EQ(*(it + 1) % 30, 0) << "건너뛴 뒤 첫 프레임은 IDR 이어야 한다";
  for (auto k = it + 1; k + 1 != sl.end(); ++k) EXPECT_EQ(*(k + 1), *k + 1);

  auto rf = refusing.snapshot();
  auto at = std::find(rf.begin(), rf.end(), 50);
  ASSERT_NE(at, rf.end());
  ASSERT_NE(at + 1, rf.end());
  EXPECT_EQ(*(at + 1), 60);
}

TEST(LiveHub, AcquireOnFirstAndReleaseOnLastSubscriber) {
  FakeControl ctl;
  LiveHub hub(ctl);
  Collector c;
  const auto a = hub.subscribe("cam", 1, c.consumer());
  const auto b = hub.subscribe("cam", 1, c.consumer());
  const auto m = hub.subscribe("cam", 0, c.consumer());
  EXPECT_EQ(ctl.acq("cam", 1), 1);
  EXPECT_EQ(ctl.acq("cam", 0), 1);
  hub.unsubscribe(a);
  EXPECT_EQ(ctl.rel("cam", 1), 0);
  hub.unsubscribe(a);  // 두 번 불러도 한 번만 센다
  hub.unsubscribe(b);
  EXPECT_EQ(ctl.rel("cam", 1), 1);
  EXPECT_EQ(ctl.rel("cam", 0), 0);
  hub.unsubscribe(m);
  EXPECT_EQ(ctl.rel("cam", 0), 1);

  // 다시 구독하면 다시 acquire
  const auto again = hub.subscribe("cam", 1, c.consumer());
  EXPECT_EQ(ctl.acq("cam", 1), 2);
  hub.unsubscribe(again);
  EXPECT_EQ(ctl.rel("cam", 1), 2);
}

TEST(LiveHub, UnsubscribeFromInsideConsumer) {
  FakeControl ctl;
  LiveHub hub(ctl);
  std::atomic<uint64_t> id{0};
  std::atomic<int> calls{0};
  id = hub.subscribe("cam", 1, [&](const nvr::StreamParams*, std::shared_ptr<const nvr::Frame>) {
    ++calls;
    hub.unsubscribe(id);
    return true;
  });
  for (int i = 0; i < 5; ++i) hub.onFrame("cam", 1, frame(i));
  // 첫 전달과 그 안의 unsubscribe(release)가 끝날 때까지 기다린 뒤, 그 뒤로 더 불리지 않는지 잠깐 더 본다.
  EXPECT_TRUE(nvr::test::waitUntil([&] { return calls.load() >= 1 && ctl.rel("cam", 1) >= 1; }));
  std::this_thread::sleep_for(200ms);
  EXPECT_EQ(calls.load(), 1);
  EXPECT_EQ(ctl.rel("cam", 1), 1);
}

// PRD R18 4 — GOP 캐시에서 꺼낸 오래된 프레임은 catch_up, 캐시의 마지막 프레임과 그 뒤는 아니다.
// Frame::rx_us 가 없으면 rx_us 는 허브 도착 시각(단조 시계, PRD R13.3.1)이다.
TEST(LiveHub, CachedFramesAreMarkedCatchUpWithArrivalTime) {
  FakeControl ctl;
  LiveHub hub(ctl);
  const int64_t before = nvr::monotonicUs();
  for (int i = 0; i < 40; ++i) hub.onFrame("cam", 1, frame(i));  // GOP 30..39 가 캐시
  std::mutex mu;
  std::vector<std::pair<int, bool>> got;
  std::vector<int64_t> rx;
  const auto id = hub.subscribeDelivery("cam", 1, [&](const LiveHub::Delivery& d) {
    std::lock_guard lk(mu);
    got.emplace_back(static_cast<int>(d.frame->ts_us / kFrameUs), d.catch_up);
    rx.push_back(d.rx_us);
    return true;
  });
  for (int i = 40; i < 43; ++i) hub.onFrame("cam", 1, frame(i));
  // 13개(캐시 30..39 + 40..42)가 올 때까지 기다리고, 넘쳐 오지 않는지 잠깐 더 본다.
  EXPECT_TRUE(nvr::test::waitUntil([&] {
    std::lock_guard lk(mu);
    return got.size() >= 13;
  }));
  std::this_thread::sleep_for(200ms);
  hub.unsubscribe(id);
  ASSERT_EQ(got.size(), 13u);
  for (size_t k = 0; k < got.size(); ++k) {
    EXPECT_EQ(got[k].first, 30 + static_cast<int>(k));
    EXPECT_EQ(got[k].second, got[k].first < 39) << got[k].first;
    EXPECT_GE(rx[k], before);
    EXPECT_LE(rx[k], nvr::monotonicUs());
  }
  EXPECT_EQ(hub.activeStreams("cam"), std::vector<int>{});
}

// PRD R13.3.1 — 수집이 채운 Frame::rx_us(마지막 RTP 수신)는 허브가 덮어쓰지 않고 그대로 넘긴다.
TEST(LiveHub, FrameRxUsIsPassedThrough) {
  FakeControl ctl;
  LiveHub hub(ctl);
  std::mutex mu;
  std::vector<int64_t> rx;
  const auto id = hub.subscribeDelivery("cam", 1, [&](const LiveHub::Delivery& d) {
    std::lock_guard lk(mu);
    rx.push_back(d.rx_us);
    return true;
  });
  const int64_t injected = nvr::monotonicUs() - 123'456;
  for (int i = 0; i < 3; ++i) {
    auto f = std::make_shared<nvr::Frame>(*frame(i));
    if (i != 2) f->rx_us = injected + i;
    hub.onFrame("cam", 1, f);
  }
  EXPECT_TRUE(nvr::test::waitUntil([&] {
    std::lock_guard lk(mu);
    return rx.size() >= 3;
  }));
  hub.unsubscribe(id);
  ASSERT_EQ(rx.size(), 3u);
  EXPECT_EQ(rx[0], injected);
  EXPECT_EQ(rx[1], injected + 1);
  EXPECT_GT(rx[2], injected + 123'456 - 1);  // 0 이면 허브 도착 시각
}

TEST(LiveHub, ActiveStreamsListsChannelsWithSubscribers) {
  FakeControl ctl;
  LiveHub hub(ctl);
  const auto a = hub.subscribe("cam", 1, [](auto, auto) { return true; });
  const auto b = hub.subscribe("cam", 5, [](auto, auto) { return true; });
  hub.subscribe("other", 2, [](auto, auto) { return true; });
  auto s = hub.activeStreams("cam");
  std::sort(s.begin(), s.end());
  EXPECT_EQ(s, (std::vector<int>{1, 5}));
  hub.unsubscribe(a);
  EXPECT_EQ(hub.activeStreams("cam"), std::vector<int>{5});
  hub.unsubscribe(b);
}

namespace {

// key 를 직접 정하는 프레임(장GOP 시험용). ts 는 frame(i) 와 같이 i * kFrameUs.
std::shared_ptr<const nvr::Frame> gopFrame(int i, bool key) {
  auto f = std::make_shared<nvr::Frame>(*frame(i));
  f->key = key;
  f->data[4] = key ? 0x65 : 0x41;
  return f;
}

struct Got {
  int i;
  bool catch_up;
};

}  // namespace

// 캐시된 GOP(3초)가 gop_cache_max_ms(2초)보다 길면 key 하나만 표시용(catch_up 아님)으로 주고, 그 뒤는 다음 key 부터.
TEST(LiveHub, LongCachedGopSendsOnlyKeyThenNextKey) {
  FakeControl ctl;
  LiveHub hub(ctl, 2000);
  for (int i = 0; i < 90; ++i) hub.onFrame("cam", 1, gopFrame(i, i == 0));  // key 0 ~ 89(약 3초)
  std::mutex mu;
  std::vector<Got> got;
  const auto id = hub.subscribeDelivery("cam", 1, [&](const LiveHub::Delivery& d) {
    std::lock_guard lk(mu);
    got.push_back({static_cast<int>(d.frame->ts_us / kFrameUs), d.catch_up});
    return true;
  });
  for (int i = 90; i < 130; ++i) hub.onFrame("cam", 1, gopFrame(i, i == 120));
  EXPECT_TRUE(nvr::test::waitUntil([&] {
    std::lock_guard lk(mu);
    return !got.empty() && got.back().i == 129;
  }));
  hub.unsubscribe(id);
  ASSERT_EQ(got.size(), 11u);
  EXPECT_EQ(got[0].i, 0);
  EXPECT_FALSE(got[0].catch_up);
  for (size_t k = 1; k < got.size(); ++k) {
    EXPECT_EQ(got[k].i, 119 + static_cast<int>(k));
    EXPECT_FALSE(got[k].catch_up);
  }
}

// 상한 안의 GOP 는 전부 따라잡기용으로 주고 마지막 프레임만 표시용이다(상한을 넉넉히 주면 3초 GOP 도 그렇다).
TEST(LiveHub, CachedGopWithinLimitIsSentWhole) {
  FakeControl ctl;
  LiveHub hub(ctl, 5000);
  for (int i = 0; i < 90; ++i) hub.onFrame("cam", 1, gopFrame(i, i == 0));
  std::mutex mu;
  std::vector<Got> got;
  const auto id = hub.subscribeDelivery("cam", 1, [&](const LiveHub::Delivery& d) {
    std::lock_guard lk(mu);
    got.push_back({static_cast<int>(d.frame->ts_us / kFrameUs), d.catch_up});
    return true;
  });
  EXPECT_TRUE(nvr::test::waitUntil([&] {
    std::lock_guard lk(mu);
    return got.size() >= 90;
  }));
  hub.unsubscribe(id);
  ASSERT_EQ(got.size(), 90u);
  for (size_t k = 0; k < got.size(); ++k) {
    EXPECT_EQ(got[k].i, static_cast<int>(k));
    EXPECT_EQ(got[k].catch_up, k < 89) << k;
  }
}

// H5-3(PRD R20.2 「녹화 쪽 세션이 필요하면 라이브 단계를 먼저 닫고 그 시청자를 녹화 채널 팬아웃으로 옮긴다」): 구독자를 다른
// stream 으로 옮기면 옛 stream 의 마지막 release · 새 stream 의 첫 acquire 가 나고, 새 stream 의 다음 key 부터 그 StreamParams 와 함께 받는다.
TEST(LiveHub, MoveSubscribersToRecordStream) {
  FakeControl ctl;
  LiveHub hub(ctl);
  nvr::StreamParams p0;
  p0.codec = nvr::Codec::H264;
  p0.width = 1920;
  p0.height = 1080;
  hub.onStreamInfo("cam", 0, p0);
  nvr::StreamParams p1 = p0;
  p1.width = 640;
  p1.height = 360;
  hub.onStreamInfo("cam", 1, p1);
  Collector c;
  const auto id = hub.subscribe("cam", 1, c.consumer());
  for (int i = 0; i < 10; ++i) hub.onFrame("cam", 1, frame(i));
  ASSERT_TRUE(c.waitCount(10));
  hub.moveSubscribers("cam", 1, 0);
  EXPECT_EQ(ctl.rel("cam", 1), 1);
  EXPECT_EQ(ctl.acq("cam", 0), 1);
  EXPECT_EQ(hub.activeStreams("cam"), std::vector<int>{0});
  for (int i = 100; i < 130; ++i) hub.onFrame("cam", 1, frame(i));  // 옛 stream 은 더 받지 않는다
  for (int i = 200; i < 235; ++i) hub.onFrame("cam", 0, frame(i));  // 210 이 key
  ASSERT_TRUE(c.waitCount(35));
  hub.unsubscribe(id);
  EXPECT_EQ(ctl.rel("cam", 0), 1);
  const auto got = c.snapshot();
  ASSERT_GE(got.size(), 35u);
  EXPECT_EQ(got[10], 210);
  EXPECT_TRUE(c.params[10]);  // 새 stream 의 StreamParams 를 다시 준다
  for (int i : got) EXPECT_TRUE(i < 10 || i >= 210) << i;
}
