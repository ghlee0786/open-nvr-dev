#include <gtest/gtest.h>

#include <kcrypto/detail/aria.hpp>

#include "test_util.hpp"

using kctest::hex;
using kctest::toHex;

namespace {

// RFC 5794 부록 A.1 · A.2 · A.3
const kctest::BlockVec kRfc5794[] = {
    {"000102030405060708090a0b0c0d0e0f", "00112233445566778899aabbccddeeff", "d718fbd6ab644c739da95f3be6451778"},
    {"000102030405060708090a0b0c0d0e0f1011121314151617", "00112233445566778899aabbccddeeff",
     "26449c1805dbe7aa25a468ce263a9e79"},
    {"000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", "00112233445566778899aabbccddeeff",
     "f92bd7c79fb72e2f2b8f80c1972d24fc"},
};

}  // namespace

TEST(Aria, Rfc5794Vectors128_192_256) {
  for (const auto& v : kRfc5794) {
    const auto k = hex(v.key), p = hex(v.pt), c = hex(v.ct);
    kcrypto::Aria aria;
    ASSERT_TRUE(aria.setKey(k.data(), k.size()));
    uint8_t out[16], back[16];
    aria.encryptBlock(p.data(), out);
    EXPECT_EQ(toHex(out, 16), v.ct) << "키 " << k.size() * 8 << "비트 암호화";
    aria.decryptBlock(c.data(), back);
    EXPECT_EQ(toHex(back, 16), v.pt) << "키 " << k.size() * 8 << "비트 복호화";
  }
}

TEST(Aria, Encrypt4MatchesSingleBlocks) {
  for (const auto& v : kRfc5794) {
    const auto k = hex(v.key);
    kcrypto::Aria aria;
    ASSERT_TRUE(aria.setKey(k.data(), k.size()));
    uint8_t in[64], one[64], four[64];
    for (int i = 0; i < 64; ++i) in[i] = static_cast<uint8_t>(i * 29 + 3);
    for (int b = 0; b < 4; ++b) aria.encryptBlock(in + 16 * b, one + 16 * b);
    aria.encrypt4(in, four);
    EXPECT_EQ(toHex(four, 64), toHex(one, 64)) << "키 " << k.size() * 8 << "비트";
  }
}

TEST(Aria, InPlaceAndRejectsBadKeyLength) {
  const auto k = hex(kRfc5794[2].key);
  kcrypto::Aria aria;
  ASSERT_TRUE(aria.setKey(k.data(), k.size()));
  auto b = hex(kRfc5794[2].pt);
  aria.encryptBlock(b.data(), b.data());
  EXPECT_EQ(toHex(b), kRfc5794[2].ct);
  aria.decryptBlock(b.data(), b.data());
  EXPECT_EQ(toHex(b), kRfc5794[2].pt);
  EXPECT_FALSE(aria.setKey(k.data(), 20));
  EXPECT_FALSE(aria.setKey(nullptr, 16));
}
