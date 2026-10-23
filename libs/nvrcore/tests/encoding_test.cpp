#include <gtest/gtest.h>

#include <string>

#include "nvrcore/encoding.h"

using namespace nvr;

namespace {
std::string toString(const std::vector<uint8_t>& v) { return {v.begin(), v.end()}; }
uint32_t crcOf(std::string_view s) { return crc32(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
}  // namespace

// RFC 4648 §10 시험 벡터
TEST(Base64, Rfc4648Vectors) {
  const std::pair<const char*, const char*> v[] = {
      {"", ""},          {"f", "Zg=="},         {"fo", "Zm8="},        {"foo", "Zm9v"},
      {"foob", "Zm9vYg=="}, {"fooba", "Zm9vYmE="}, {"foobar", "Zm9vYmFy"},
  };
  for (auto [plain, enc] : v) {
    EXPECT_EQ(base64Encode(std::string_view(plain)), enc);
    auto dec = base64Decode(enc);
    ASSERT_TRUE(dec.has_value()) << enc;
    EXPECT_EQ(toString(*dec), plain);
  }
}

TEST(Base64, BinaryRoundTripAndLenientInput) {
  std::vector<uint8_t> all(256);
  for (int i = 0; i < 256; ++i) all[i] = static_cast<uint8_t>(i);
  auto enc = base64Encode(all);
  EXPECT_EQ(base64Decode(enc), all);
  // 줄바꿈 · 채움 없는 입력도 받는다.
  EXPECT_EQ(toString(*base64Decode("Zm9v\r\nYmE")), "fooba");
}

TEST(Base64, RejectsInvalid) {
  EXPECT_FALSE(base64Decode("Zm9v!").has_value());
  EXPECT_FALSE(base64Decode("Z").has_value());
  EXPECT_FALSE(base64Decode("Zg==Zg").has_value());
}

TEST(Hex, KnownValues) {
  const std::vector<uint8_t> b{0x00, 0x01, 0xab, 0xff};
  EXPECT_EQ(hexEncode(b), "0001abff");
  EXPECT_EQ(hexDecode("0001ABff"), b);
  EXPECT_FALSE(hexDecode("abc").has_value());
  EXPECT_FALSE(hexDecode("zz").has_value());
  EXPECT_EQ(hexEncode({}), "");
}

TEST(Crc32, KnownValues) {
  EXPECT_EQ(crcOf(""), 0u);
  EXPECT_EQ(crcOf("123456789"), 0xCBF43926u);  // CRC-32/ISO-HDLC 확인값
  EXPECT_EQ(crcOf("The quick brown fox jumps over the lazy dog"), 0x414FA339u);
}

TEST(Crc32, ChainsLikeZlib) {
  std::string_view s = "123456789";
  auto p = reinterpret_cast<const uint8_t*>(s.data());
  EXPECT_EQ(crc32(p + 4, 5, crc32(p, 4)), 0xCBF43926u);
}
