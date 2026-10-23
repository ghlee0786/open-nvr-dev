#include <gtest/gtest.h>

#include <string>

#include "nvrcore/encoding.h"
#include "nvrcore/legacy_hash.h"

using namespace nvr;

// RFC 1321 부록 A.5
TEST(Md5, Rfc1321Vectors) {
  const std::pair<const char*, const char*> v[] = {
      {"", "d41d8cd98f00b204e9800998ecf8427e"},
      {"a", "0cc175b9c0f1b6a831c399e269772661"},
      {"abc", "900150983cd24fb0d6963f7d28e17f72"},
      {"message digest", "f96b697d7cb7938d525a2f31aaf161d0"},
      {"abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b"},
      {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789", "d174ab98d277d9f5a5611c2c9f419d9f"},
      {"12345678901234567890123456789012345678901234567890123456789012345678901234567890",
       "57edf4a22be3c955ac49da2e2107b67a"},
  };
  for (auto [m, h] : v) EXPECT_EQ(md5Hex(m), h) << m;
}

// FIPS 180 예제(SHA-1)
TEST(Sha1, Fips180Vectors) {
  EXPECT_EQ(hexEncode(sha1("abc")), "a9993e364706816aba3e25717850c26c9cd0d89d");
  EXPECT_EQ(hexEncode(sha1("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
            "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
  EXPECT_EQ(hexEncode(sha1("")), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
  std::string million(1000000, 'a');
  EXPECT_EQ(hexEncode(sha1(million)), "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

// 채움 경계(55 · 56 · 64 바이트)에서 블록 수가 바뀌는 곳
TEST(Md5, PaddingBoundaries) {
  EXPECT_EQ(md5Hex(std::string(55, 'a')), "ef1772b6dff9a122358552954ad0df65");
  EXPECT_EQ(md5Hex(std::string(56, 'a')), "3b0c8ac703f828b04c6c197006d17218");
  EXPECT_EQ(md5Hex(std::string(64, 'a')), "014842d480b571495a4a0363793f7367");
}
