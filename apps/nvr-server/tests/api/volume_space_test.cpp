// 볼륨 공간 캐시(api/volume_space.h) 시험 — fs::space 는 끊긴 네트워크 볼륨에서 오래 막힐 수 있다. 재기는 캐시의 작업 스레드만
// 하고, 읽기(주 루프의 SSE storage · 요청 스레드의 GET /system/health)는 재는 중에도 기다리지 않는다(t17t bbdf MINOR 1 · 총괄).
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

#include "api/volume_space.h"

using namespace std::chrono_literals;
using nvr::server::api::VolumeSpace;

namespace {

template <class F>
bool eventually(F f, std::chrono::milliseconds limit = 5s) {
  const auto end = std::chrono::steady_clock::now() + limit;
  while (std::chrono::steady_clock::now() < end) {
    if (f()) return true;
    std::this_thread::sleep_for(5ms);
  }
  return f();
}

// fs::space 대신 — release 전까지 막힌다(끊긴 네트워크 볼륨), 그 뒤에는 answer 를 준다
struct SlowSpace {
  std::shared_ptr<std::promise<void>> gate = std::make_shared<std::promise<void>>();
  std::shared_future<void> opened = gate->get_future().share();
  std::shared_ptr<std::atomic<int>> calls = std::make_shared<std::atomic<int>>(0);
  std::shared_ptr<std::atomic<bool>> fail = std::make_shared<std::atomic<bool>>(false);
  VolumeSpace::SpaceFn fn() const {
    return [opened = opened, calls = calls, fail = fail](const std::filesystem::path&) -> std::optional<VolumeSpace::Space> {
      ++*calls;
      opened.wait();
      if (*fail) return std::nullopt;
      return VolumeSpace::Space{100, 40};
    };
  }
  void release() { gate->set_value(); }
};

template <class F>
std::chrono::milliseconds took(F f) {
  const auto t0 = std::chrono::steady_clock::now();
  f();
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
}

}  // namespace

TEST(VolumeSpace, ReadsNeverWaitForSlowMeasure) {
  SlowSpace slow;
  VolumeSpace cache(20ms, slow.fn());
  const std::filesystem::path vol = "X:/nvr/rec";
  cache.setVolumes({vol});
  ASSERT_TRUE(eventually([&] { return *slow.calls >= 1; }));  // 재는 스레드가 막혔다
  std::optional<VolumeSpace::Entry> e;
  EXPECT_LT(took([&] { e = cache.get(vol); }).count(), 100);
  EXPECT_FALSE(e);  // 아직 잰 적 없음
  slow.release();
  ASSERT_TRUE(eventually([&] { return cache.get(vol) && cache.get(vol)->space; }));
  e = cache.get(vol);
  EXPECT_EQ(e->space->total, 100u);
  EXPECT_EQ(e->space->free, 40u);
  EXPECT_GT(e->measured_us, 0);

  // 못 재면 공간은 비고 잰 시각은 그때로
  const int64_t first = e->measured_us;
  *slow.fail = true;
  ASSERT_TRUE(eventually([&] { return cache.get(vol) && !cache.get(vol)->space; }));
  EXPECT_GE(cache.get(vol)->measured_us, first);
  EXPECT_FALSE(cache.get("Y:/other"));  // 대상 밖
}

TEST(VolumeSpace, DestroyDoesNotWaitForBlockedMeasure) {
  SlowSpace slow;
  auto cache = std::make_unique<VolumeSpace>(20ms, slow.fn());
  cache->setVolumes({"X:/nvr/rec"});
  ASSERT_TRUE(eventually([&] { return *slow.calls >= 1; }));
  EXPECT_LT(took([&] { cache.reset(); }).count(), 200);  // 종료가 끊긴 볼륨에 묶이지 않는다
  slow.release();                                         // 떼어 둔 스레드는 그 뒤에 조용히 끝난다
}

// 주 루프 쪽(저장 정리 · 감시)은 오래된 캐시를 '모름'으로 다룬다 — fresh 는 max_age 안에 잰 것만 준다.
TEST(VolumeSpace, FreshTreatsOldMeasureAsUnknown) {
  VolumeSpace cache(20ms, [](const std::filesystem::path&) { return std::optional(VolumeSpace::Space{100, 40}); });
  const std::filesystem::path vol = "X:/nvr/rec";
  EXPECT_FALSE(cache.fresh(vol, 60'000'000));  // 아직 안 잼
  cache.setVolumes({vol});
  ASSERT_TRUE(eventually([&] { return cache.fresh(vol, 60'000'000).has_value(); }));
  EXPECT_EQ(cache.fresh(vol, 60'000'000)->space->total, 100u);
  std::this_thread::sleep_for(5ms);
  EXPECT_FALSE(cache.fresh(vol, 0));  // 0µs 보다 오래됐다 — 모름
}

// 끊긴 NAS 하나의 재기가 막혀도 다른 볼륨(로컬)은 계속 새로 잰다 — 차례로 재면 로컬까지 30초 뒤 '모름'이 되어 용량 정리가
// 멈추고 디스크가 차 녹화가 멈출 수 있다(t17t c19e MINOR 1 · 총괄 결함). 막힌 볼륨의 재기는 쌓이지 않는다(볼륨당 한 번에 하나).
TEST(VolumeSpace, BlockedVolumeDoesNotStallOthers) {
  SlowSpace slow;
  auto local_calls = std::make_shared<std::atomic<int>>(0);
  const std::filesystem::path nas = "X:/nas/rec", local = "C:/nvr/rec";
  VolumeSpace cache(20ms, [slow_fn = slow.fn(), local_calls, local](const std::filesystem::path& p) {
    if (p == local) {
      ++*local_calls;
      return std::optional(VolumeSpace::Space{200, 80});
    }
    return slow_fn(p);
  });
  cache.setVolumes({nas, local});  // 막히는 NAS 가 앞
  ASSERT_TRUE(eventually([&] { return *slow.calls >= 1; }));
  ASSERT_TRUE(eventually([&] { return cache.fresh(local, 30'000'000).has_value(); }));
  EXPECT_EQ(cache.get(local)->space->free, 80u);
  const int64_t first = cache.get(local)->measured_us;
  ASSERT_TRUE(eventually([&] { return cache.get(local)->measured_us > first; }));  // 다시 잰다
  ASSERT_TRUE(eventually([&] { return *local_calls >= 5; }));
  EXPECT_FALSE(cache.get(nas));    // 아직 못 잼
  EXPECT_EQ(*slow.calls, 1);       // 막힌 재기가 쌓이지 않는다
  slow.release();
  ASSERT_TRUE(eventually([&] { return cache.get(nas) && cache.get(nas)->space; }));
}
