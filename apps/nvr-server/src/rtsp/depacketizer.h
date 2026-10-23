#pragma once
// RTP 헤더 읽기와 H.264(RFC 6184: Single NAL · STAP-A · FU-A) · H.265(RFC 7798: Single · AP · FU) 재조립.
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "nvrcore/nal.h"
#include "nvrcore/types.h"

namespace nvr::server::rtsp {

struct RtpPacket {
  uint8_t payload_type = 0;
  bool marker = false;
  uint16_t seq = 0;
  uint32_t timestamp = 0;
  uint32_t ssrc = 0;
  std::span<const uint8_t> payload;  // CSRC · 확장 헤더 · 패딩을 뺀 페이로드
};

// 버전 2 가 아니거나 길이가 맞지 않으면 nullopt
std::optional<RtpPacket> parseRtp(std::span<const uint8_t> packet);

struct AccessUnit {
  std::vector<uint8_t> data;  // Annex-B(4바이트 시작 코드). key 면 파라미터셋을 포함한다.
  uint32_t rtp_ts = 0;
  bool key = false;
};

// 패킷을 순서대로 받아 AU 를 sink 로 낸다. AU 경계는 마커 비트 또는 타임스탬프 변경이다.
// 시퀀스가 비면 진행 중인 AU 와 그 패킷이 속한 AU 를 버리고 다음 키프레임까지 기다린다(처음에도 키프레임부터 낸다).
// UDP 순서 뒤바뀜은 다루지 않는다 — 늦게 온 패킷은 버리고 손실로 센다.
class Depacketizer {
 public:
  using Sink = std::function<void(AccessUnit&&)>;
  Depacketizer(nvr::Codec codec, nvr::nal::ParamSets sdp_params, Sink sink);

  void push(const RtpPacket& p);
  uint64_t lost() const { return lost_; }
  // SDP 와 대역 내에서 지금까지 얻은 파라미터셋
  const nvr::nal::ParamSets& paramSets() const { return ps_; }

 private:
  void appendNal(std::span<const uint8_t> nal);
  void appendH264(std::span<const uint8_t> pl);
  void appendH265(std::span<const uint8_t> pl);
  void markBroken();
  void flush();
  void resetAu();

  nvr::Codec codec_;
  nvr::nal::ParamSets ps_;
  Sink sink_;
  static constexpr int16_t kMaxMisorder = 100;  // RFC 3550 A.1

  bool started_ = false;
  uint16_t expected_seq_ = 0;
  bool has_bad_seq_ = false;
  uint16_t bad_seq_ = 0;
  uint64_t lost_ = 0;
  bool waiting_key_ = true;

  bool in_au_ = false;
  uint32_t au_ts_ = 0;
  bool au_broken_ = false;
  bool in_fu_ = false;
  std::vector<uint8_t> au_;
};

}  // namespace nvr::server::rtsp
