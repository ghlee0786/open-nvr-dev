#pragma once
// Media 프로토콜 프레이밍(PRD R13). 모든 정수는 리틀 엔디언이다.
//   Header 16B: 0 u16 magic · 2 u8 type · 3 u8 flags · 4 u32 stream_id · 8 u32 payload_len · 12 u32 reserved(0)
//   FRAME payload(R13.3.1): 0 i64 ts_us · 8 u32 frame_flags · 12 u8 codec · 13 u8[3] 0
//                           [헤더 flags bit0 이면 16 i64 rx_us · 24 i64 tx_us] · 16 또는 32 부터 Annex-B
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "nvrcore/types.h"

namespace nvr::media {

enum class MsgType : uint8_t {
  Hello = 1,
  HelloOk = 2,
  Error = 3,
  OpenLive = 10,
  OpenPlayback = 11,
  Control = 12,
  Close = 13,
  StreamInfo = 20,
  Frame = 21,
  Gap = 22,
  Eos = 23,
  Ping = 30,
  Pong = 31,
};

inline constexpr uint16_t kMagic = 0x4D4E;  // 바이트 순서로는 "NM"
inline constexpr size_t kHeaderSize = 16;
// payload 상한(R13.4). S→C 는 FRAME 메타 32B 를 포함한 값이다.
inline constexpr uint32_t kMaxS2CPayload = 16u << 20;
inline constexpr uint32_t kMaxC2SPayload = 64u << 10;     // 인증 뒤 C→S(JSON 제어만)
inline constexpr uint32_t kMaxPreAuthPayload = 4u << 10;  // HELLO_OK 전(HELLO 하나)
[[deprecated("kMaxS2CPayload · kMaxC2SPayload · kMaxPreAuthPayload 를 쓴다")]]
inline constexpr uint32_t kMaxPayload = kMaxS2CPayload;

// 헤더 flags bit0(FRAME 에서만): payload 에 rx_us · tx_us 시각 확장 16B 가 있다. bit1~7 은 받는 쪽이 무시한다.
inline constexpr uint8_t kMsgFlagFrameTimes = 1;

struct Header {
  MsgType type{};
  uint8_t flags = 0;
  uint32_t stream_id = 0;
  uint32_t payload_len = 0;
};

struct Message {
  Header header;
  std::vector<uint8_t> payload;
  // payload 를 JSON 으로 읽는다. 비었거나 JSON 이 아니면 null.
  nlohmann::json json() const;
};

// 헤더 + payload. payload 가 kMaxS2CPayload 를 넘으면 std::length_error 를 던진다.
std::vector<uint8_t> encode(MsgType type, uint32_t stream_id, std::span<const uint8_t> payload, uint8_t flags = 0);
std::vector<uint8_t> encodeJson(MsgType type, uint32_t stream_id, const nlohmann::json& payload);

// bit5~31 은 예약 — 보낼 때 0 이고, 받는 쪽은 지우지 않고 그대로 둔다(무시).
enum FrameFlag : uint32_t {
  kFrameKey = 1,
  kFrameReverseGopBegin = 2,
  kFrameReverseGopEnd = 4,
  kFrameDiscontinuity = 8,
  kFrameCatchUp = 16,  // GOP 캐시의 표시 시점이 지난 프레임 — 디코딩만, 표시 안 함(R18.2)
};

struct FrameMeta {
  int64_t ts_us = 0;
  uint32_t frame_flags = 0;
  nvr::Codec codec = nvr::Codec::Unknown;
  // (rx_us, tx_us) — 서버 단조 시계(nvr::monotonicUs). 있으면 헤더 flags bit0 과 시각 확장 16B 를 싣는다(라이브).
  std::optional<std::pair<int64_t, int64_t>> times;
};

inline constexpr size_t kFrameMetaSize = 16;       // 시각 확장 없는 FRAME 메타
inline constexpr size_t kFrameTimesMetaSize = 32;  // 시각 확장 있는 FRAME 메타
// FRAME 메시지(헤더 포함) 안 tx_us 의 오프셋 — 송신 직전에 이 자리만 고쳐 쓴다.
inline constexpr size_t kFrameTxOffset = kHeaderSize + 24;

// FRAME 메시지 전체. meta.times 가 있으면 헤더 flags bit0 + 32B 메타, 없으면 16B 메타 뒤에 Annex-B.
std::vector<uint8_t> encodeFrame(uint32_t stream_id, const FrameMeta& meta, std::span<const uint8_t> annexb);
// FRAME payload 를 나눈다. 돌려주는 span 은 payload 를 가리킨다(Annex-B 만).
// header.flags bit0 인데 32B 보다, 아니면 16B 보다 짧으면 nullopt — 프로토콜 오류다(R13.3.1).
std::optional<std::pair<FrameMeta, std::span<const uint8_t>>> decodeFrame(const Header& header,
                                                                          std::span<const uint8_t> payload);
// 헤더 flags 를 보지 않는 옛 해석(시각 확장 없음으로 본다).
[[deprecated("decodeFrame(const Header&, payload) 를 쓴다")]]
std::optional<std::pair<FrameMeta, std::span<const uint8_t>>> decodeFrame(std::span<const uint8_t> payload);

// 스트림에서 메시지를 잘라 낸다. 부분 수신과 여러 메시지 연속 수신을 다룬다.
// magic 이 틀리거나 payload_len 이 상한(기본 kMaxS2CPayload)을 넘으면 failed 가 되고 그 뒤로는 아무것도 내지 않는다.
class Decoder {
 public:
  void feed(const uint8_t* data, size_t n);
  std::optional<Message> next();
  bool failed() const { return failed_; }
  // 이후 next() 가 받는 payload 상한. 서버는 인증 전 kMaxPreAuthPayload, 뒤 kMaxC2SPayload 를 건다.
  void setMaxPayload(uint32_t max) { max_payload_ = max; }

 private:
  std::vector<uint8_t> buf_;
  size_t pos_ = 0;  // buf_ 에서 아직 소비하지 않은 첫 바이트
  uint32_t max_payload_ = kMaxS2CPayload;
  bool failed_ = false;
};

}  // namespace nvr::media
