#include <gtest/gtest.h>

#include "nvrcore/types.h"

using namespace nvr;

// rx_us 0 은 "모름"(LiveHub 가 도착 시각으로 채운다), clock_unsynced 는 수집 · 녹화가 세울 때만 참이다.
TEST(Types, FrameTimingFieldsDefaultToUnknown) {
  Frame f;
  EXPECT_EQ(f.rx_us, 0);
  EXPECT_FALSE(f.clock_unsynced);
}
