// nal::spsMaxReorder 시험 — H.264 는 VUI bitstream_restriction, H.265 는 SPS 본문의 sps_max_num_reorder_pics.
#include <gtest/gtest.h>

#include <optional>

#include "nvrcore/encoding.h"
#include "nvrcore/nal.h"

using namespace nvr;
using Bytes = std::vector<uint8_t>;

namespace {

Bytes hex(std::string_view s) { return *hexDecode(s); }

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
  w.ue(19);      // 320 / 16 - 1
  w.ue(14);      // 240 / 16 - 1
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

const Bytes kH264Pps = hex("68ce3c80");
const Bytes kH265Vps = hex("40010c02ffff0160000003008000000300000300ba000004021024");
// libkvazaar 320x240, gop=8(계층 B) / gop=lp-g4d3t1(저지연 P). ffprobe 의 has_b_frames 가 7 · 0 이다.
const Bytes kH265SpsGop8 =
    hex("4201020160000003008000000300000300ba0000a00a080f16820464932ac04040000003004000000642");
const Bytes kH265SpsLowDelay =
    hex("4201020160000003008000000300000300ba0000a00a080f1717924cab01010000030001000003001908");

}  // namespace

TEST(NalReorder, H264SpsMaxReorder) {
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

TEST(NalReorder, H265SpsMaxReorder) {
  EXPECT_EQ(nal::spsMaxReorder(Codec::H265, kH265SpsGop8), 7);
  EXPECT_EQ(nal::spsMaxReorder(Codec::H265, kH265SpsLowDelay), 0);
  EXPECT_EQ(nal::spsResolution(Codec::H265, kH265SpsGop8), std::make_pair(320, 240));
  EXPECT_FALSE(nal::spsMaxReorder(Codec::H265, kH265Vps).has_value());
}
