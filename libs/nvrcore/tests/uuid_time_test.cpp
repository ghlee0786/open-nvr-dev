#include <gtest/gtest.h>

#include <set>
#include <stdexcept>

#include "nvrcore/time.h"
#include "nvrcore/types.h"
#include "nvrcore/uuid.h"

using namespace nvr;

TEST(Uuid, ParseStrRoundTrip) {
  auto u = Uuid::parse("123E4567-e89b-12d3-A456-426614174000");
  ASSERT_TRUE(u.has_value());
  EXPECT_EQ(u->bytes[0], 0x12);
  EXPECT_EQ(u->bytes[15], 0x00);
  EXPECT_EQ(u->str(), "123e4567-e89b-12d3-a456-426614174000");
  EXPECT_EQ(Uuid::parse(u->str()), u);
}

TEST(Uuid, RejectsMalformed) {
  EXPECT_FALSE(Uuid::parse("").has_value());
  EXPECT_FALSE(Uuid::parse("123e4567e89b12d3a456426614174000").has_value());
  EXPECT_FALSE(Uuid::parse("123e4567-e89b-12d3-a456-42661417400g").has_value());
  EXPECT_FALSE(Uuid::parse("123e4567-e89b-12d3-a456_426614174000").has_value());
}

TEST(Uuid, GenerateIsV4AndUnique) {
  std::set<Uuid> seen;
  for (int i = 0; i < 1000; ++i) {
    Uuid u = Uuid::generate();
    EXPECT_EQ(u.bytes[6] >> 4, 4);
    EXPECT_EQ(u.bytes[8] & 0xC0, 0x80);
    EXPECT_FALSE(u.isNil());
    auto s = u.str();
    EXPECT_EQ(Uuid::parse(s), u);
    EXPECT_TRUE(seen.insert(u).second);
  }
  EXPECT_TRUE(Uuid{}.isNil());
}

TEST(Time, DayOfAndDayStart) {
  EXPECT_EQ(dayOf(0), "19700101");
  EXPECT_EQ(dayOf(-1), "19691231");
  const int64_t d = 1792713600LL * 1000000;  // 2026-10-23T00:00:00Z
  EXPECT_EQ(dayStartUs("20261023"), d);
  EXPECT_EQ(dayOf(d), "20261023");
  EXPECT_EQ(dayOf(d - 1), "20261022");
  EXPECT_EQ(dayOf(d + 86400LL * 1000000 - 1), "20261023");
  EXPECT_EQ(dayStartUs("20240229"), 1709164800LL * 1000000);
  EXPECT_EQ(dayStartUs(dayOf(d + 12345678)), d);
}

TEST(Time, DayStartRejectsBadInput) {
  EXPECT_THROW(dayStartUs("2026103"), std::invalid_argument);
  EXPECT_THROW(dayStartUs("2026-10-2"), std::invalid_argument);
  EXPECT_THROW(dayStartUs("20230229"), std::invalid_argument);
  EXPECT_THROW(dayStartUs("20261301"), std::invalid_argument);
}

TEST(Time, IsoUtc) {
  EXPECT_EQ(isoUtc(0), "1970-01-01T00:00:00.000000Z");
  EXPECT_EQ(isoUtc(1792713600LL * 1000000 + 3723000123), "2026-10-23T01:02:03.000123Z");
  int64_t now = nowUs();
  EXPECT_GT(now, 1700000000LL * 1000000);
}

TEST(Types, CodecNames) {
  for (Codec c : {Codec::H264, Codec::H265, Codec::MJPEG, Codec::AAC, Codec::G711U, Codec::G711A, Codec::META})
    EXPECT_EQ(codecFromName(codecName(c)), c);
  EXPECT_STREQ(codecName(Codec::H265), "h265");
  EXPECT_EQ(codecFromName("vp9"), Codec::Unknown);
  EXPECT_EQ(static_cast<int>(Codec::META), 32);
}
