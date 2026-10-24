#pragma once
// RTP 헤더 읽기와 H.264(RFC 6184: Single NAL · STAP-A · FU-A) · H.265(RFC 7798: Single · AP · FU) 재조립.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "nvrcore/nal.h"
#include "nvrcore/types.h"

namespace nvr::server::rtsp {

class FramePool;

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

// AU 상한(PRD R23): Annex-B 바이트 16 MiB − 32(Media FRAME payload 16 MiB 에 메타 32 B 가 함께 실린다, R13.4) ·
// NAL 1,024개(끼워 넣는 파라미터셋은 세지 않는다). 넘으면 그 AU 를 버리고 다음 키프레임까지 기다린다.
inline constexpr size_t kMaxAuBytes = (16u << 20) - 32;
inline constexpr size_t kMaxAuNals = 1024;

struct AccessUnit {
  std::vector<uint8_t> data;  // Annex-B(4바이트 시작 코드). key 면 파라미터셋을 포함한다.
  uint32_t rtp_ts = 0;
  bool key = false;
  int64_t rx_us = 0;  // 이 AU 의 마지막 RTP 패킷 수신 시각(push 에 준 값)
};

// 패킷을 순서대로 받아 AU 를 sink 로 낸다. AU 경계는 마커 비트 또는 타임스탬프 변경이며, 완성되는 즉시
// push 안에서 sink 를 부른다(큐 · 타이머 없음 — PRD R18).
// 시퀀스가 비면 진행 중인 AU 와 그 패킷이 속한 AU 를 버리고 다음 키프레임까지 기다린다(처음에도 키프레임부터 낸다).
// UDP 순서 뒤바뀜은 다루지 않는다 — 늦게 온 패킷은 버리고 손실로 센다.
// 페이로드는 AU 버퍼로 한 번만 복사한다. 키프레임에 없는 파라미터셋은 IRAP NAL 바로 앞에 끼워 넣어
// 나중에 AU 전체를 다시 복사하지 않는다.
class Depacketizer {
 public:
  using Sink = std::function<void(AccessUnit&&)>;
  // pool 이 있으면 AU 버퍼를 거기서 받는다(없으면 그때그때 할당).
  Depacketizer(nvr::Codec codec, nvr::nal::ParamSets sdp_params, Sink sink, FramePool* pool = nullptr);

  void push(const RtpPacket& p, int64_t rx_us = 0);
  uint64_t lost() const { return lost_; }
  // SDP 와 대역 내에서 지금까지 얻은 파라미터셋
  const nvr::nal::ParamSets& paramSets() const { return ps_; }

 private:
  void appendNal(std::span<const uint8_t> nal);
  void beginNal(int type);
  void endNal();
  void addMissingParamSets();
  void appendH264(std::span<const uint8_t> pl);
  void appendH265(std::span<const uint8_t> pl);
  void markBroken();
  void flush();
  void resetAu();

  static constexpr int16_t kMaxMisorder = 100;  // RFC 3550 A.1
  enum : uint8_t { kVps = 1, kSps = 2, kPps = 4 };

  nvr::Codec codec_;
  nvr::nal::ParamSets ps_;
  Sink sink_;
  FramePool* pool_;
  uint8_t required_ps_;
  bool started_ = false;
  uint16_t expected_seq_ = 0;
  bool has_bad_seq_ = false;
  uint16_t bad_seq_ = 0;
  uint64_t lost_ = 0;
  bool waiting_key_ = true;

  bool in_au_ = false;
  uint32_t au_ts_ = 0;
  int64_t au_rx_us_ = 0;
  bool au_broken_ = false;
  bool au_key_ = false, au_vcl_ = false;
  uint8_t au_ps_ = 0;  // 이 AU 에 들어 있는 파라미터셋(kVps · kSps · kPps)
  size_t au_nals_ = 0;
  bool in_fu_ = false;
  size_t nal_start_ = 0;  // 지금 쓰고 있는 NAL 의 시작 코드 위치
  std::vector<uint8_t> au_;
};

}  // namespace nvr::server::rtsp
