#include <gtest/gtest.h>

// 툴체인 · vcpkg · ctest 연결이 살아 있는지만 본다.
TEST(Smoke, ToolchainWorks) {
  EXPECT_EQ(__cplusplus >= 202002L, true);
}
