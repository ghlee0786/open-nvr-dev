#pragma once
// Media 프로토콜 프레이밍(PRD R13). 모든 정수는 리틀 엔디언이다.
//   Header 16B: 0 u16 magic · 2 u8 type · 3 u8 flags · 4 u32 stream_id · 8 u32 payload_len · 12 u32 reserved(0)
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
inline constexpr uint32_t kMaxPayload = 32u << 20;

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

// 헤더 + payload. payload 가 kMaxPayload 를 넘으면 std::length_error 를 던진다.
std::vector<uint8_t> encode(MsgType type, uint32_t stream_id, std::span<const uint8_t> payload, uint8_t flags = 0);
std::vector<uint8_t> encodeJson(MsgType type, uint32_t stream_id, const nlohmann::json& payload);

enum FrameFlag : uint32_t {
  kFrameKey = 1,
  kFrameReverseGopBegin = 2,
  kFrameReverseGopEnd = 4,
  kFrameDiscontinuity = 8,
};

struct FrameMeta {
  int64_t ts_us = 0;
  uint32_t frame_flags = 0;
  nvr::Codec codec = nvr::Codec::Unknown;
};

inline constexpr size_t kFrameMetaSize = 16;

// FRAME 메시지 전체. payload = i64 ts_us · u32 frame_flags · u8 codec · u8[3] 0 · Annex-B
std::vector<uint8_t> encodeFrame(uint32_t stream_id, const FrameMeta& meta, std::span<const uint8_t> annexb);
// FRAME payload 를 나눈다. 돌려주는 span 은 payload 를 가리킨다. 16B 보다 짧으면 nullopt.
std::optional<std::pair<FrameMeta, std::span<const uint8_t>>> decodeFrame(std::span<const uint8_t> payload);

// 스트림에서 메시지를 잘라 낸다. 부분 수신과 여러 메시지 연속 수신을 다룬다.
// magic 이 틀리거나 payload_len 이 kMaxPayload 를 넘으면 failed 가 되고 그 뒤로는 아무것도 내지 않는다.
class Decoder {
 public:
  void feed(const uint8_t* data, size_t n);
  std::optional<Message> next();
  bool failed() const { return failed_; }

 private:
  std::vector<uint8_t> buf_;
  size_t pos_ = 0;  // buf_ 에서 아직 소비하지 않은 첫 바이트
  bool failed_ = false;
};

}  // namespace nvr::media
