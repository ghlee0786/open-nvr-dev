#pragma once
// H.264 / H.265 Annex-B NAL 도구. 서버는 디코딩하지 않으므로 키프레임 판정 · 파라미터셋 · 해상도 · 재정렬 수만 다룬다.
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "nvrcore/types.h"

namespace nvr::nal {

// 시작 코드(00 00 01 · 00 00 00 01)를 뺀 NAL 본문 목록. 본문 끝의 0 채움(trailing_zero_8bits)은 뺀다.
std::vector<std::span<const uint8_t>> splitAnnexB(std::span<const uint8_t> data);

// H264 는 IDR(5), H265 는 IRAP(16..21) NAL 이 있으면 키프레임이다.
bool isKeyframe(Codec codec, std::span<const uint8_t> au);

// NAL 본문(시작 코드 없음)
struct ParamSets {
  std::vector<uint8_t> vps, sps, pps;
  // H264 는 SPS · PPS, H265 는 VPS · SPS · PPS 가 다 있을 때
  bool complete(Codec codec) const;
};

// au 안의 파라미터셋으로 ps 를 갱신한다(새로 본 것으로 덮어쓴다).
void collectParamSets(Codec codec, std::span<const uint8_t> au, ParamSets& ps);
// au 가 완전한 파라미터셋(H264 SPS·PPS / H265 VPS·SPS·PPS)을 이미 담고 있는지
bool hasParamSets(Codec codec, std::span<const uint8_t> au);
// 00 00 00 01 시작 코드로 (VPS) SPS PPS 를 잇는다.
std::vector<uint8_t> toAnnexB(const ParamSets& ps, Codec codec);
// au 가 파라미터셋을 담고 있지 않으면 앞에 붙인다(담고 있으면 그대로 복사).
std::vector<uint8_t> prependParamSets(Codec codec, const ParamSets& ps, std::span<const uint8_t> au);
// SPS NAL 본문(NAL 헤더 포함, 시작 코드 없음)에서 크롭을 적용한 (width, height)
std::optional<std::pair<int, int>> spsResolution(Codec codec, std::span<const uint8_t> sps_nal);
// SPS 의 최대 재정렬 프레임 수(0 이 아니면 B-프레임이 있다). H.264 는 VUI bitstream_restriction 의
// max_num_reorder_frames, H.265 는 가장 높은 하위 계층의 sps_max_num_reorder_pics. 적혀 있지 않으면 nullopt.
std::optional<int> spsMaxReorder(Codec codec, std::span<const uint8_t> sps_nal);

}  // namespace nvr::nal
