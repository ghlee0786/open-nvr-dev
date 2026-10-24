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

namespace {

// 시험용 SPS 를 비트 단위로 짓는다. 끝에 rbsp_trailing_bits 를 붙이고 에뮬레이션 방지 바이트를 넣는다.
class SpsWriter {
 public:
  void bits(uint32_t v, int n) {
    for (int i = n - 1; i >= 0; --i) bits_.push_back((v >> i) & 1);
  }
  void ue(uint32_t v) {
    const uint32_t x = v + 1;
    int len = 0;
    while ((x >> len) > 1) ++len;
    bits(0, len);
    bits(x, len + 1);
  }
  Bytes nal(uint8_t header) {
    bits(1, 1);
    while (bits_.size() % 8) bits_.push_back(0);
    Bytes out{header};
    int zeros = 0;
    for (size_t i = 0; i < bits_.size(); i += 8) {
      uint8_t b = 0;
      for (size_t k = 0; k < 8; ++k) b = static_cast<uint8_t>(b << 1 | bits_[i + k]);
      if (zeros >= 2 && b <= 3) {
        out.push_back(3);
        zeros = 0;
      }
      zeros = b == 0 ? zeros + 1 : 0;
      out.push_back(b);
    }
    return out;
  }

 private:
  std::vector<int> bits_;
};

// 320x240 Baseline SPS. vui 가 있으면 타이밍 · NAL HRD 를 거쳐 bitstream_restriction(reorder)까지 쓴다.
Bytes h264Sps(bool vui, std::optional<uint32_t> reorder) {
  SpsWriter w;
  w.bits(66, 8);
  w.bits(0xC01F, 16);  // constraint_set 플래그 · level_idc
  w.ue(0);             // seq_parameter_set_id
  w.ue(0);             // log2_max_frame_num_minus4
  w.ue(2);             // pic_order_cnt_type
  w.ue(1);             // max_num_ref_frames
  w.bits(0, 1);
  w.ue(19);  // 320 / 16 - 1
  w.ue(14);  // 240 / 16 - 1
  w.bits(1, 1);  // frame_mbs_only_flag
  w.bits(1, 1);  // direct_8x8_inference_flag
  w.bits(0, 1);  // frame_cropping_flag
  w.bits(vui, 1);
  if (vui) {
    w.bits(1, 1);  // aspect_ratio_info_present_flag
    w.bits(255, 8);
    w.bits(1, 16);
    w.bits(1, 16);
    w.bits(0, 3);  // overscan · video_signal_type · chroma_loc
    w.bits(1, 1);  // timing_info_present_flag
    w.bits(1, 32);
    w.bits(50, 32);
    w.bits(1, 1);
    w.bits(1, 1);  // nal_hrd_parameters_present_flag
    w.ue(0);       // cpb_cnt_minus1
    w.bits(0, 8);
    w.ue(1000);
    w.ue(2000);
    w.bits(0, 1);
    w.bits(0, 20);
    w.bits(0, 1);  // vcl_hrd_parameters_present_flag
    w.bits(0, 1);  // low_delay_hrd_flag
    w.bits(0, 1);  // pic_struct_present_flag
    w.bits(reorder.has_value(), 1);
    if (reorder) {
      w.bits(1, 1);
      w.ue(2);
      w.ue(1);
      w.ue(16);
      w.ue(16);
      w.ue(*reorder);
      w.ue(*reorder + 1);
    }
  }
  return w.nal(0x67);
}

// libkvazaar 320x240, gop=8(계층 B) / gop=lp-g4d3t1(저지연 P). ffprobe 의 has_b_frames 가 7 · 0 이다.
const Bytes kH265SpsGop8 =
    hex("4201020160000003008000000300000300ba0000a00a080f16820464932ac04040000003004000000642");
const Bytes kH265SpsLowDelay =
    hex("4201020160000003008000000300000300ba0000a00a080f1717924cab01010000030001000003001908");

}  // namespace

TEST(Nal, H264SpsMaxReorder) {
  for (uint32_t n : {0u, 2u, 4u}) {
    const Bytes sps = h264Sps(true, n);
    EXPECT_EQ(nal::spsMaxReorder(Codec::H264, sps), static_cast<int>(n));
    EXPECT_EQ(nal::spsResolution(Codec::H264, sps), std::make_pair(320, 240));
  }
  // bitstream_restriction 이 없거나 VUI 가 없으면 모른다.
  EXPECT_FALSE(nal::spsMaxReorder(Codec::H264, h264Sps(true, std::nullopt)).has_value());
  EXPECT_FALSE(nal::spsMaxReorder(Codec::H264, h264Sps(false, std::nullopt)).has_value());
  EXPECT_EQ(nal::spsResolution(Codec::H264, h264Sps(false, std::nullopt)), std::make_pair(320, 240));
  EXPECT_FALSE(nal::spsMaxReorder(Codec::H264, kH264Pps).has_value());
  // VUI 중간에서 끊긴 SPS 도 해상도는 낸다.
  Bytes cut = h264Sps(true, 2u);
  cut.resize(cut.size() - 6);
  EXPECT_FALSE(nal::spsMaxReorder(Codec::H264, cut).has_value());
  EXPECT_EQ(nal::spsResolution(Codec::H264, cut), std::make_pair(320, 240));
}

TEST(Nal, H265SpsMaxReorder) {
  EXPECT_EQ(nal::spsMaxReorder(Codec::H265, kH265SpsGop8), 7);
  EXPECT_EQ(nal::spsMaxReorder(Codec::H265, kH265SpsLowDelay), 0);
  EXPECT_EQ(nal::spsResolution(Codec::H265, kH265SpsGop8), std::make_pair(320, 240));
  EXPECT_FALSE(nal::spsMaxReorder(Codec::H265, kH265Vps).has_value());
}
