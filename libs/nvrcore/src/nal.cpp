#include "nvrcore/nal.h"

namespace nvr::nal {

namespace {

constexpr uint8_t kStartCode[4] = {0, 0, 0, 1};

int nalType(Codec codec, std::span<const uint8_t> nal) {
  if (nal.empty()) return -1;
  if (codec == Codec::H264) return nal[0] & 0x1F;
  if (codec == Codec::H265) return (nal[0] >> 1) & 0x3F;
  return -1;
}

enum class PsKind { None, Vps, Sps, Pps };

PsKind psKind(Codec codec, std::span<const uint8_t> nal) {
  int t = nalType(codec, nal);
  if (codec == Codec::H264) return t == 7 ? PsKind::Sps : t == 8 ? PsKind::Pps : PsKind::None;
  if (codec == Codec::H265) return t == 32 ? PsKind::Vps : t == 33 ? PsKind::Sps : t == 34 ? PsKind::Pps : PsKind::None;
  return PsKind::None;
}

bool isAud(Codec codec, std::span<const uint8_t> nal) {
  int t = nalType(codec, nal);
  return (codec == Codec::H264 && t == 9) || (codec == Codec::H265 && t == 35);
}

// RBSP 비트 읽기. 에뮬레이션 방지 바이트(00 00 03 의 03)는 미리 걷어 낸다.
class BitReader {
 public:
  explicit BitReader(std::span<const uint8_t> nal) {
    rbsp_.reserve(nal.size());
    int zeros = 0;
    for (uint8_t b : nal) {
      if (zeros >= 2 && b == 3) {
        zeros = 0;
        continue;
      }
      zeros = b == 0 ? zeros + 1 : 0;
      rbsp_.push_back(b);
    }
  }
  bool ok() const { return !overrun_; }
  uint32_t bits(int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; ++i) v = v << 1 | bit();
    return v;
  }
  void skip(size_t n) {
    pos_ += n;
    if (pos_ > rbsp_.size() * 8) overrun_ = true;
  }
  uint32_t bit() {
    if (pos_ >= rbsp_.size() * 8) {
      overrun_ = true;
      return 0;
    }
    uint32_t v = (rbsp_[pos_ / 8] >> (7 - pos_ % 8)) & 1;
    ++pos_;
    return v;
  }
  uint32_t ue() {
    int lead = 0;
    while (bit() == 0) {
      if (overrun_ || ++lead > 31) {
        overrun_ = true;
        return 0;
      }
    }
    return lead ? ((1u << lead) - 1 + bits(lead)) : 0;
  }
  int32_t se() {
    uint32_t k = ue();
    return (k & 1) ? static_cast<int32_t>((k + 1) / 2) : -static_cast<int32_t>(k / 2);
  }

 private:
  std::vector<uint8_t> rbsp_;
  size_t pos_ = 0;
  bool overrun_ = false;
};

struct SpsInfo {
  std::optional<std::pair<int, int>> size;
  std::optional<int> reorder;
};

// hrd_parameters() 를 건너뛴다(H.264 E.1.2). cpb_cnt 가 규격 밖이면 false.
bool skipH264Hrd(BitReader& r) {
  uint32_t cpb_cnt = r.ue() + 1;
  if (cpb_cnt > 32) return false;
  r.skip(8);  // bit_rate_scale · cpb_size_scale
  for (uint32_t i = 0; i < cpb_cnt; ++i) {
    r.ue();   // bit_rate_value_minus1
    r.ue();   // cpb_size_value_minus1
    r.bit();  // cbr_flag
  }
  r.skip(20);  // 지연 길이 필드 넷(각 5비트)
  return true;
}

// vui_parameters() 의 bitstream_restriction 에 있는 max_num_reorder_frames. 없으면 nullopt.
std::optional<int> h264VuiReorder(BitReader& r) {
  if (r.bit()) {  // aspect_ratio_info_present_flag
    if (r.bits(8) == 255) r.skip(32);  // Extended_SAR: sar_width · sar_height
  }
  if (r.bit()) r.bit();  // overscan_info_present_flag → overscan_appropriate_flag
  if (r.bit()) {         // video_signal_type_present_flag
    r.skip(4);           // video_format · video_full_range_flag
    if (r.bit()) r.skip(24);  // colour_description_present_flag
  }
  if (r.bit()) {  // chroma_loc_info_present_flag
    r.ue();
    r.ue();
  }
  if (r.bit()) r.skip(65);  // timing_info: num_units_in_tick · time_scale · fixed_frame_rate_flag
  const bool nal_hrd = r.bit();
  if (nal_hrd && !skipH264Hrd(r)) return std::nullopt;
  const bool vcl_hrd = r.bit();
  if (vcl_hrd && !skipH264Hrd(r)) return std::nullopt;
  if (nal_hrd || vcl_hrd) r.bit();  // low_delay_hrd_flag
  r.bit();                          // pic_struct_present_flag
  if (!r.bit()) return std::nullopt;  // bitstream_restriction_flag
  r.bit();  // motion_vectors_over_pic_boundaries_flag
  for (int i = 0; i < 4; ++i) r.ue();  // max_bytes_per_pic_denom … log2_max_mv_length_vertical
  const uint32_t reorder = r.ue();
  r.ue();  // max_dec_frame_buffering
  if (!r.ok() || reorder > 16) return std::nullopt;
  return static_cast<int>(reorder);
}

SpsInfo h264Sps(std::span<const uint8_t> nal) {
  SpsInfo out;
  BitReader r(nal.subspan(1));
  uint32_t profile_idc = r.bits(8);
  r.skip(16);  // constraint_set 플래그 · level_idc
  r.ue();      // seq_parameter_set_id
  uint32_t chroma_format_idc = 1;
  bool separate_colour_plane = false;
  switch (profile_idc) {
    case 100: case 110: case 122: case 244: case 44: case 83: case 86:
    case 118: case 128: case 138: case 139: case 134: case 135: {
      chroma_format_idc = r.ue();
      if (chroma_format_idc == 3) separate_colour_plane = r.bit();
      r.ue();  // bit_depth_luma_minus8
      r.ue();  // bit_depth_chroma_minus8
      r.bit(); // qpprime_y_zero_transform_bypass_flag
      if (r.bit()) {  // seq_scaling_matrix_present_flag
        int lists = chroma_format_idc != 3 ? 8 : 12;
        for (int i = 0; i < lists; ++i) {
          if (!r.bit()) continue;
          int size = i < 6 ? 16 : 64;
          int last = 8, next = 8;
          for (int j = 0; j < size && next != 0; ++j) {
            next = (last + r.se() + 256) % 256;
            if (next != 0) last = next;
          }
        }
      }
      break;
    }
    default:
      break;
  }
  r.ue();  // log2_max_frame_num_minus4
  uint32_t poc_type = r.ue();
  if (poc_type == 0) {
    r.ue();  // log2_max_pic_order_cnt_lsb_minus4
  } else if (poc_type == 1) {
    r.bit();
    r.se();
    r.se();
    uint32_t n = r.ue();
    if (n > 255) return out;
    for (uint32_t i = 0; i < n; ++i) r.se();
  }
  r.ue();   // max_num_ref_frames
  r.bit();  // gaps_in_frame_num_value_allowed_flag
  uint32_t w_mbs = r.ue() + 1;
  uint32_t h_units = r.ue() + 1;
  uint32_t frame_mbs_only = r.bit();
  if (!frame_mbs_only) r.bit();  // mb_adaptive_frame_field_flag
  r.bit();                       // direct_8x8_inference_flag
  uint32_t crop_l = 0, crop_r = 0, crop_t = 0, crop_b = 0;
  if (r.bit()) {
    crop_l = r.ue();
    crop_r = r.ue();
    crop_t = r.ue();
    crop_b = r.ue();
  }
  if (!r.ok()) return out;
  uint32_t chroma_array_type = separate_colour_plane ? 0 : chroma_format_idc;
  uint32_t sub_w = (chroma_format_idc == 1 || chroma_format_idc == 2) ? 2 : 1;
  uint32_t sub_h = chroma_format_idc == 1 ? 2 : 1;
  uint32_t crop_x = chroma_array_type == 0 ? 1 : sub_w;
  uint32_t crop_y = (chroma_array_type == 0 ? 1 : sub_h) * (2 - frame_mbs_only);
  int64_t w = int64_t(w_mbs) * 16 - int64_t(crop_x) * (crop_l + crop_r);
  int64_t h = int64_t(2 - frame_mbs_only) * h_units * 16 - int64_t(crop_y) * (crop_t + crop_b);
  if (w > 0 && h > 0 && w <= 65535 && h <= 65535) out.size = std::pair<int, int>{static_cast<int>(w), static_cast<int>(h)};
  if (r.bit()) out.reorder = h264VuiReorder(r);  // vui_parameters_present_flag
  return out;
}

SpsInfo h265Sps(std::span<const uint8_t> nal) {
  SpsInfo out;
  if (nal.size() < 2) return out;
  BitReader r(nal.subspan(2));
  r.skip(4);  // sps_video_parameter_set_id
  uint32_t max_sub_layers_minus1 = r.bits(3);
  r.skip(1);  // sps_temporal_id_nesting_flag
  // profile_tier_level(1, max_sub_layers_minus1): 일반 프로파일 88비트 + general_level_idc 8비트
  r.skip(96);
  bool sub_profile[8] = {}, sub_level[8] = {};
  for (uint32_t i = 0; i < max_sub_layers_minus1; ++i) {
    sub_profile[i] = r.bit();
    sub_level[i] = r.bit();
  }
  if (max_sub_layers_minus1 > 0)
    for (uint32_t i = max_sub_layers_minus1; i < 8; ++i) r.skip(2);  // reserved_zero_2bits
  for (uint32_t i = 0; i < max_sub_layers_minus1; ++i) {
    if (sub_profile[i]) r.skip(88);
    if (sub_level[i]) r.skip(8);
  }
  r.ue();  // sps_seq_parameter_set_id
  uint32_t chroma_format_idc = r.ue();
  bool separate_colour_plane = false;
  if (chroma_format_idc == 3) separate_colour_plane = r.bit();
  uint32_t w = r.ue(), h = r.ue();
  uint32_t l = 0, rt = 0, t = 0, b = 0;
  if (r.bit()) {  // conformance_window_flag
    l = r.ue();
    rt = r.ue();
    t = r.ue();
    b = r.ue();
  }
  if (!r.ok()) return out;
  uint32_t chroma_array_type = separate_colour_plane ? 0 : chroma_format_idc;
  uint32_t sub_w = (chroma_array_type == 1 || chroma_array_type == 2) ? 2 : 1;
  uint32_t sub_h = chroma_array_type == 1 ? 2 : 1;
  int64_t width = int64_t(w) - int64_t(sub_w) * (l + rt);
  int64_t height = int64_t(h) - int64_t(sub_h) * (t + b);
  if (width > 0 && height > 0 && width <= 65535 && height <= 65535)
    out.size = std::pair<int, int>{static_cast<int>(width), static_cast<int>(height)};
  // H.265 는 재정렬 수가 VUI 가 아니라 SPS 본문(sps_max_num_reorder_pics)에 있다. 가장 높은 하위 계층 값을 쓴다.
  r.ue();  // bit_depth_luma_minus8
  r.ue();  // bit_depth_chroma_minus8
  r.ue();  // log2_max_pic_order_cnt_lsb_minus4
  const bool all_layers = r.bit();  // sps_sub_layer_ordering_info_present_flag
  uint32_t reorder = 0;
  for (uint32_t i = all_layers ? 0 : max_sub_layers_minus1; i <= max_sub_layers_minus1; ++i) {
    r.ue();  // sps_max_dec_pic_buffering_minus1
    reorder = r.ue();
    r.ue();  // sps_max_latency_increase_plus1
  }
  if (r.ok() && reorder <= 16) out.reorder = static_cast<int>(reorder);
  return out;
}

void appendNal(std::vector<uint8_t>& out, const std::vector<uint8_t>& nal) {
  if (nal.empty()) return;
  out.insert(out.end(), std::begin(kStartCode), std::end(kStartCode));
  out.insert(out.end(), nal.begin(), nal.end());
}

}  // namespace

std::vector<std::span<const uint8_t>> splitAnnexB(std::span<const uint8_t> d) {
  std::vector<std::span<const uint8_t>> out;
  const size_t n = d.size();
  size_t start = SIZE_MAX;  // 현재 NAL 본문의 시작
  auto close = [&](size_t end) {
    while (end > start && d[end - 1] == 0) --end;  // 다음 4바이트 시작 코드의 00 · trailing_zero_8bits
    if (end > start) out.push_back(d.subspan(start, end - start));
  };
  for (size_t i = 0; i + 2 < n;) {
    if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
      if (start != SIZE_MAX) close(i);
      i += 3;
      start = i;
    } else {
      // d[i+2] 가 0 이 아니면 그 앞 두 자리에서는 시작 코드가 시작될 수 없다.
      i += d[i + 2] > 1 ? 3 : 1;
    }
  }
  if (start != SIZE_MAX) close(n);
  return out;
}

bool isKeyframe(Codec codec, std::span<const uint8_t> au) {
  for (auto nal : splitAnnexB(au)) {
    int t = nalType(codec, nal);
    if (codec == Codec::H264 && t == 5) return true;
    if (codec == Codec::H265 && t >= 16 && t <= 21) return true;
  }
  return false;
}

bool ParamSets::complete(Codec codec) const {
  if (codec == Codec::H264) return !sps.empty() && !pps.empty();
  if (codec == Codec::H265) return !vps.empty() && !sps.empty() && !pps.empty();
  return false;
}

void collectParamSets(Codec codec, std::span<const uint8_t> au, ParamSets& ps) {
  for (auto nal : splitAnnexB(au)) {
    switch (psKind(codec, nal)) {
      case PsKind::Vps: ps.vps.assign(nal.begin(), nal.end()); break;
      case PsKind::Sps: ps.sps.assign(nal.begin(), nal.end()); break;
      case PsKind::Pps: ps.pps.assign(nal.begin(), nal.end()); break;
      case PsKind::None: break;
    }
  }
}

bool hasParamSets(Codec codec, std::span<const uint8_t> au) {
  bool vps = false, sps = false, pps = false;
  for (auto nal : splitAnnexB(au)) {
    switch (psKind(codec, nal)) {
      case PsKind::Vps: vps = true; break;
      case PsKind::Sps: sps = true; break;
      case PsKind::Pps: pps = true; break;
      case PsKind::None: break;
    }
  }
  if (codec == Codec::H264) return sps && pps;
  if (codec == Codec::H265) return vps && sps && pps;
  return false;
}

std::vector<uint8_t> toAnnexB(const ParamSets& ps, Codec codec) {
  std::vector<uint8_t> out;
  if (codec == Codec::H265) appendNal(out, ps.vps);
  appendNal(out, ps.sps);
  appendNal(out, ps.pps);
  return out;
}

std::vector<uint8_t> prependParamSets(Codec codec, const ParamSets& ps, std::span<const uint8_t> au) {
  if (hasParamSets(codec, au)) return {au.begin(), au.end()};
  // AUD 가 있으면 AU 의 첫 NAL 이어야 하므로 그 뒤에 넣는다.
  size_t at = 0;
  auto nals = splitAnnexB(au);
  if (!nals.empty() && isAud(codec, nals.front()))
    at = static_cast<size_t>(nals.front().data() + nals.front().size() - au.data());
  std::vector<uint8_t> params = toAnnexB(ps, codec);
  std::vector<uint8_t> out;
  out.reserve(au.size() + params.size());
  out.insert(out.end(), au.begin(), au.begin() + at);
  out.insert(out.end(), params.begin(), params.end());
  out.insert(out.end(), au.begin() + at, au.end());
  return out;
}

std::optional<std::pair<int, int>> spsResolution(Codec codec, std::span<const uint8_t> sps_nal) {
  if (psKind(codec, sps_nal) != PsKind::Sps) return std::nullopt;
  return (codec == Codec::H264 ? h264Sps(sps_nal) : h265Sps(sps_nal)).size;
}

std::optional<int> spsMaxReorder(Codec codec, std::span<const uint8_t> sps_nal) {
  if (psKind(codec, sps_nal) != PsKind::Sps) return std::nullopt;
  return (codec == Codec::H264 ? h264Sps(sps_nal) : h265Sps(sps_nal)).reorder;
}

}  // namespace nvr::nal
