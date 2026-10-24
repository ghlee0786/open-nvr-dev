// kcrypto::SecretBytes(PRD R1.3): 잠금 메모리 · 이동만 · 소멸 때 제로화.
#include <gtest/gtest.h>

#include <cstring>
#include <type_traits>
#include <utility>

#include <kcrypto/secret_bytes.hpp>

static_assert(!std::is_copy_constructible_v<kcrypto::SecretBytes>);
static_assert(!std::is_copy_assignable_v<kcrypto::SecretBytes>);
static_assert(std::is_nothrow_move_constructible_v<kcrypto::SecretBytes>);

TEST(SecretBytes, LockedZeroFilledAndCopiesInput) {
  kcrypto::SecretBytes z(32);
  ASSERT_EQ(z.size(), 32u);
  EXPECT_TRUE(z.locked());
  for (const uint8_t b : z.span()) EXPECT_EQ(b, 0);

  const uint8_t key[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  kcrypto::SecretBytes s(key, sizeof(key));
  ASSERT_EQ(s.size(), sizeof(key));
  EXPECT_EQ(std::memcmp(s.data(), key, sizeof(key)), 0);

  kcrypto::SecretBytes empty;
  EXPECT_TRUE(empty.empty());
  EXPECT_EQ(empty.data(), nullptr);
}

TEST(SecretBytes, MoveTransfersOwnership) {
  const uint8_t key[8] = {9, 8, 7, 6, 5, 4, 3, 2};
  kcrypto::SecretBytes a(key, sizeof(key));
  const uint8_t* p = a.data();
  kcrypto::SecretBytes b(std::move(a));
  EXPECT_EQ(b.data(), p);
  EXPECT_EQ(a.data(), nullptr);
  EXPECT_EQ(a.size(), 0u);
  EXPECT_FALSE(a.locked());

  kcrypto::SecretBytes c(4);
  c = std::move(b);
  EXPECT_EQ(c.data(), p);
  EXPECT_EQ(std::memcmp(c.data(), key, sizeof(key)), 0);
  EXPECT_EQ(b.data(), nullptr);
}
