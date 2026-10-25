// 프로세스 안 와치독(PRD R22.1): 박동이 상한 넘게 멈추면 종료 콜백을 한 번 부르고, 멈춘 와치독은 부르지 않는다.
#include "app/watchdog.h"

#include <gtest/gtest.h>

#include <atomic>

#include "support/test_support.h"

using namespace std::chrono_literals;
using nvr::server::app::Watchdog;

TEST(Watchdog, StallCallsOnStallOnce) {
  std::atomic<int> calls{0};
  Watchdog wd(50ms, [&] { ++calls; });
  ASSERT_TRUE(nvr::test::waitUntil([&] { return calls.load() == 1; }, 10s));
  wd.beat();  // 알린 뒤에는 다시 감시하지 않는다
  wd.stop();
  EXPECT_EQ(calls.load(), 1);
}

TEST(Watchdog, StoppedWatchdogNeverFires) {
  std::atomic<int> calls{0};
  {
    Watchdog wd(std::chrono::hours(1), [&] { ++calls; });
    wd.beat();
    wd.stop();
    wd.stop();  // 여러 번 불러도 된다
  }
  EXPECT_EQ(calls.load(), 0);
}
