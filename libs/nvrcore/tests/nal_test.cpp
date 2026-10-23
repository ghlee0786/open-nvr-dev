#include <gtest/gtest.h>

#include "nvrcore/encoding.h"
#include "nvrcore/nal.h"

using namespace nvr;
using Bytes = std::vector<uint8_t>;

namespace {

Bytes hex(std::string_view s) { return *hexDecode(s); }

Bytes join(std::initializer_list<Bytes> parts) {
  Bytes out;
  for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end());
  return out;
}

const Bytes k3 = {0, 0, 1}, k4 = {0, 0, 0, 1};

// nvr-deps 의 ffmpeg 로 testsrc 한 장을 인코딩해 얻은 실제 파라미터셋(시작 코드 없음)
// libopenh264, 1280x720(Constrained Baseline)
const Bytes kH264Sps720 = hex("6742c01f8c6805005bb0101e1108d4");
const Bytes kH264Pps = hex("68ce3c80");
// libopenh264, 1920x1080 — 1088 로 인코딩하고 frame_cropping 으로 8줄을 자른다
const Bytes kH264Sps1080 = hex("6742c0288c680780227e5c0407844235");
// libkvazaar, 1280x720 / 1920x1080 (Main)
const Bytes kH265Vps = hex("40010c02ffff0160000003008000000300000300ba000004021024");
const Bytes kH265Sps720 =
    hex("4201020160000003008000000300000300ba0000a00280802d16c100864932ac04040000030004000003007820");
const Bytes kH265Sps1080 =
    hex("4201020160000003008000000300000300ba0000a003c08010e5b04021924cab01010000030001000003001e08");
const Bytes kH265Pps = hex("4401c062460a6480");

}  // namespace

TEST(Nal, SplitAnnexBMixedStartCodes) {
  Bytes a = {0x67, 1, 2}, b = {0x68, 3}, c = {0x65, 0, 0, 3, 0, 4};
  Bytes stream = join({k4, a, k3, b, k4, c, {0, 0}});  // 끝의 trailing_zero 도 섞는다
  auto nals = nal::splitAnnexB(stream);
  ASSERT_EQ(nals.size(), 3u);
  EXPECT_EQ(Bytes(nals[0].begin(), nals[0].end()), a);
  EXPECT_EQ(Bytes(nals[1].begin(), nals[1].end()), b);
  EXPECT_EQ(Bytes(nals[2].begin(), nals[2].end()), c);
}

TEST(Nal, SplitAnnexBEdgeCases) {
  EXPECT_TRUE(nal::splitAnnexB({}).empty());
  Bytes no_start = {0x65, 1, 2, 3};
  EXPECT_TRUE(nal::splitAnnexB(no_start).empty());
  Bytes only = join({k3, {0x41}});
  ASSERT_EQ(nal::splitAnnexB(only).size(), 1u);
  // 시작 코드만 연달아 있으면 빈 NAL 은 내지 않는다.
  Bytes empties = join({k4, k3, {0x41, 9}});
  auto n = nal::splitAnnexB(empties);
  ASSERT_EQ(n.size(), 1u);
  EXPECT_EQ(n[0].size(), 2u);
}

TEST(Nal, H264SpsResolution) {
  auto r = nal::spsResolution(Codec::H264, kH264Sps720);
  ASSERT_TRUE(r.has_value());
  EXPECT_EQ(*r, std::make_pair(1280, 720));
  auto r2 = nal::spsResolution(Codec::H264, kH264Sps1080);
  ASSERT_TRUE(r2.has_value());
  EXPECT_EQ(*r2, std::make_pair(1920, 1080));
  EXPECT_FALSE(nal::spsResolution(Codec::H264, kH264Pps).has_value());
  EXPECT_FALSE(nal::spsResolution(Codec::H264, Bytes{0x67, 0x42}).has_value());
}

TEST(Nal, H265SpsResolution) {
  auto r = nal::spsResolution(Codec::H265, kH265Sps720);
  ASSERT_TRUE(r.has_value());
  EXPECT_EQ(*r, std::make_pair(1280, 720));
  auto r2 = nal::spsResolution(Codec::H265, kH265Sps1080);
  ASSERT_TRUE(r2.has_value());
  EXPECT_EQ(*r2, std::make_pair(1920, 1080));
  EXPECT_FALSE(nal::spsResolution(Codec::H265, kH265Vps).has_value());
}

TEST(Nal, KeyframeDetection) {
  Bytes idr = join({k4, {0x65, 0x88}});
  Bytes p = join({k4, {0x41, 0x9a}});
  EXPECT_TRUE(nal::isKeyframe(Codec::H264, idr));
  EXPECT_FALSE(nal::isKeyframe(Codec::H264, p));
  EXPECT_TRUE(nal::isKeyframe(Codec::H264, join({k4, kH264Sps720, k4, kH264Pps, k3, {0x65, 1}})));
  // H.265: IDR_W_RADL(19) · CRA(21) 는 IRAP, TRAIL_R(1) 은 아니다.
  EXPECT_TRUE(nal::isKeyframe(Codec::H265, join({k4, {19 << 1, 1, 0xaf}})));
  EXPECT_TRUE(nal::isKeyframe(Codec::H265, join({k4, {21 << 1, 1, 0xaf}})));
  EXPECT_FALSE(nal::isKeyframe(Codec::H265, join({k4, {1 << 1, 1, 0xaf}})));
  EXPECT_FALSE(nal::isKeyframe(Codec::H265, join({k4, {22 << 1, 1, 0xaf}})));
}

TEST(Nal, CollectAndPrependH264) {
  Bytes key = join({k4, kH264Sps720, k4, kH264Pps, k4, {0x65, 0x88, 0x84}});
  nal::ParamSets ps;
  EXPECT_FALSE(ps.complete(Codec::H264));
  nal::collectParamSets(Codec::H264, key, ps);
  EXPECT_TRUE(ps.complete(Codec::H264));
  EXPECT_EQ(ps.sps, kH264Sps720);
  EXPECT_EQ(ps.pps, kH264Pps);
  EXPECT_TRUE(nal::hasParamSets(Codec::H264, key));
  EXPECT_EQ(nal::toAnnexB(ps, Codec::H264), join({k4, kH264Sps720, k4, kH264Pps}));

  Bytes bare = join({k4, {0x65, 0x88, 0x84}});
  EXPECT_FALSE(nal::hasParamSets(Codec::H264, bare));
  Bytes withPs = nal::prependParamSets(Codec::H264, ps, bare);
  EXPECT_EQ(withPs, key);
  EXPECT_EQ(nal::prependParamSets(Codec::H264, ps, key), key);  // 이미 있으면 그대로

  // AUD 는 AU 의 첫 NAL 로 남는다.
  Bytes aud = join({k4, {0x09, 0xf0}, k4, {0x65, 0x88}});
  Bytes withAud = nal::prependParamSets(Codec::H264, ps, aud);
  EXPECT_EQ(withAud, join({k4, {0x09, 0xf0}, k4, kH264Sps720, k4, kH264Pps, k4, {0x65, 0x88}}));
}

TEST(Nal, CollectAndPrependH265) {
  nal::ParamSets ps;
  Bytes params = join({k4, kH265Vps, k4, kH265Sps720, k4, kH265Pps});
  nal::collectParamSets(Codec::H265, params, ps);
  EXPECT_TRUE(ps.complete(Codec::H265));
  EXPECT_EQ(nal::toAnnexB(ps, Codec::H265), params);
  Bytes idr = join({k4, {19 << 1, 1, 0xaf, 0x10}});
  Bytes key = nal::prependParamSets(Codec::H265, ps, idr);
  EXPECT_EQ(key, join({params, idr}));
  EXPECT_TRUE(nal::hasParamSets(Codec::H265, key));
  EXPECT_TRUE(nal::isKeyframe(Codec::H265, key));
  // VPS 가 빠지면 H.265 파라미터셋으로는 불완전하다.
  Bytes noVps = join({k4, kH265Sps720, k4, kH265Pps, idr});
  EXPECT_FALSE(nal::hasParamSets(Codec::H265, noVps));
}
