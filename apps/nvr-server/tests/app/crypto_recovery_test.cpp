// 암호 모듈 자동 복귀(PRD R1.2 · R15): ERROR 30초 뒤 kc_init 한 번 · 실패하면 되풀이하지 않음 · 새 ERROR 마다 다시 한 번.
#include <gtest/gtest.h>

#include <atomic>

#include "app/crypto_recovery.h"
#include "support/test_support.h"

using namespace std::chrono_literals;
using nvr::server::app::CryptoRecovery;

namespace {

struct Fake {
  std::atomic<kc_state> state{KC_STATE_APPROVED};
  std::atomic<bool> init_ok{true};
  std::atomic<int> inits{0}, errors{0}, ok{0}, failed{0}, polls{0};

  CryptoRecovery make(std::chrono::milliseconds delay) {
    CryptoRecovery::Options o;
    o.delay = delay;
    o.poll = 5ms;
    o.state = [this] {
      ++polls;
      return state.load();
    };
    o.init = [this] {
      ++inits;
      state = init_ok ? KC_STATE_APPROVED : KC_STATE_ERROR;
      return init_ok ? KC_OK : KC_ERR_SELFTEST;
    };
    return CryptoRecovery(std::move(o), {[this] { ++errors; }, [this](bool r) { ++(r ? ok : failed); }});
  }
  // 감시가 n 번 더 돌 때까지
  bool polled(int n) {
    const int until = polls + n;
    return nvr::test::waitUntil([&] { return polls >= until; }, 10s);
  }
};

}  // namespace

TEST(CryptoRecoveryTest, DefaultsFollowThePrd) {
  CryptoRecovery::Options o;
  EXPECT_EQ(o.delay, 30s);
  EXPECT_LE(o.poll, 1s);
}

TEST(CryptoRecoveryTest, ReinitializesOnceAfterTheDelayAndRearmsAfterApproved) {
  Fake f;
  auto r = f.make(50ms);
  r.start();
  ASSERT_TRUE(f.polled(5));
  EXPECT_EQ(f.inits, 0);  // APPROVED 동안은 부르지 않는다
  for (int n = 1; n <= 2; ++n) {
    f.state = KC_STATE_ERROR;
    ASSERT_TRUE(nvr::test::waitUntil([&] { return f.ok == n; }, 10s));
    EXPECT_EQ(f.errors, n);
    ASSERT_TRUE(f.polled(10));
    EXPECT_EQ(f.inits, n);
  }
  EXPECT_EQ(f.failed, 0);
}

TEST(CryptoRecoveryTest, WaitsForTheDelay) {
  Fake f;
  auto r = f.make(1h);
  r.start();
  f.state = KC_STATE_ERROR;
  ASSERT_TRUE(nvr::test::waitUntil([&] { return f.errors == 1; }, 10s));
  ASSERT_TRUE(f.polled(20));
  EXPECT_EQ(f.inits, 0);
}

TEST(CryptoRecoveryTest, FailedAttemptIsNotRepeated) {
  Fake f;
  f.init_ok = false;
  auto r = f.make(10ms);
  r.start();
  f.state = KC_STATE_ERROR;
  ASSERT_TRUE(nvr::test::waitUntil([&] { return f.failed == 1; }, 10s));
  ASSERT_TRUE(f.polled(30));
  EXPECT_EQ(f.inits, 1);
  EXPECT_EQ(f.errors, 1);  // 같은 ERROR 를 새로 들어간 것으로 세지 않는다
}
