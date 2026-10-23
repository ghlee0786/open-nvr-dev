#include "nvrcore/media_protocol.h"

#include <cstring>
#include <stdexcept>

namespace nvr::media {

namespace {

template <class T>
void putLe(uint8_t* p, T v) {
  for (size_t i = 0; i < sizeof(T); ++i) p[i] = static_cast<uint8_t>(static_cast<uint64_t>(v) >> (8 * i));
}

template <class T>
T getLe(const uint8_t* p) {
  uint64_t v = 0;
  for (size_t i = 0; i < sizeof(T); ++i) v |= uint64_t(p[i]) << (8 * i);
  return static_cast<T>(v);
}

std::vector<uint8_t> makeMessage(MsgType type, uint32_t stream_id, size_t payload_len, uint8_t flags) {
  if (payload_len > kMaxS2CPayload) throw std::length_error("Media payload 가 kMaxS2CPayload 를 넘는다");
  std::vector<uint8_t> out(kHeaderSize + payload_len);
  putLe<uint16_t>(out.data(), kMagic);
  out[2] = static_cast<uint8_t>(type);
  out[3] = flags;
  putLe<uint32_t>(out.data() + 4, stream_id);
  putLe<uint32_t>(out.data() + 8, static_cast<uint32_t>(payload_len));
  putLe<uint32_t>(out.data() + 12, 0);
  return out;
}

}  // namespace

nlohmann::json Message::json() const {
  if (payload.empty()) return nullptr;
  auto j = nlohmann::json::parse(payload.begin(), payload.end(), nullptr, false);
  return j.is_discarded() ? nlohmann::json(nullptr) : j;
}

std::vector<uint8_t> encode(MsgType type, uint32_t stream_id, std::span<const uint8_t> payload, uint8_t flags) {
  auto out = makeMessage(type, stream_id, payload.size(), flags);
  if (!payload.empty()) std::memcpy(out.data() + kHeaderSize, payload.data(), payload.size());
  return out;
}

std::vector<uint8_t> encodeJson(MsgType type, uint32_t stream_id, const nlohmann::json& payload) {
  // 카메라 이름 등에 깨진 UTF-8 이 섞여도 예외로 세션을 끊지 않는다.
  std::string s = payload.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  return encode(type, stream_id, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(s.data()), s.size()));
}

std::vector<uint8_t> encodeFrame(uint32_t stream_id, const FrameMeta& meta, std::span<const uint8_t> annexb) {
  const size_t meta_size = meta.times ? kFrameTimesMetaSize : kFrameMetaSize;
  auto out = makeMessage(MsgType::Frame, stream_id, meta_size + annexb.size(), meta.times ? kMsgFlagFrameTimes : 0);
  uint8_t* p = out.data() + kHeaderSize;
  putLe<int64_t>(p, meta.ts_us);
  putLe<uint32_t>(p + 8, meta.frame_flags);
  p[12] = static_cast<uint8_t>(meta.codec);
  p[13] = p[14] = p[15] = 0;
  if (meta.times) {
    putLe<int64_t>(p + 16, meta.times->first);
    putLe<int64_t>(p + 24, meta.times->second);
  }
  if (!annexb.empty()) std::memcpy(p + meta_size, annexb.data(), annexb.size());
  return out;
}

std::optional<std::pair<FrameMeta, std::span<const uint8_t>>> decodeFrame(const Header& header,
                                                                          std::span<const uint8_t> payload) {
  const bool times = header.flags & kMsgFlagFrameTimes;
  const size_t meta_size = times ? kFrameTimesMetaSize : kFrameMetaSize;
  if (payload.size() < meta_size) return std::nullopt;
  FrameMeta m;
  m.ts_us = getLe<int64_t>(payload.data());
  m.frame_flags = getLe<uint32_t>(payload.data() + 8);
  m.codec = static_cast<nvr::Codec>(payload[12]);
  if (times) m.times = std::pair{getLe<int64_t>(payload.data() + 16), getLe<int64_t>(payload.data() + 24)};
  return std::pair{m, payload.subspan(meta_size)};
}

std::optional<std::pair<FrameMeta, std::span<const uint8_t>>> decodeFrame(std::span<const uint8_t> payload) {
  return decodeFrame(Header{MsgType::Frame}, payload);
}

void Decoder::feed(const uint8_t* data, size_t n) {
  if (failed_ || n == 0) return;
  // 소비한 앞부분이 쌓이면 한 번에 당긴다(매 메시지마다 erase 하지 않게).
  if (pos_ > 0 && pos_ >= buf_.size() / 2) {
    buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(pos_));
    pos_ = 0;
  }
  buf_.insert(buf_.end(), data, data + n);
}

std::optional<Message> Decoder::next() {
  if (failed_) return std::nullopt;
  size_t avail = buf_.size() - pos_;
  if (avail < kHeaderSize) return std::nullopt;
  const uint8_t* p = buf_.data() + pos_;
  if (getLe<uint16_t>(p) != kMagic) {
    failed_ = true;
    return std::nullopt;
  }
  Message m;
  m.header.type = static_cast<MsgType>(p[2]);
  m.header.flags = p[3];
  m.header.stream_id = getLe<uint32_t>(p + 4);
  m.header.payload_len = getLe<uint32_t>(p + 8);
  if (m.header.payload_len > max_payload_) {
    failed_ = true;
    return std::nullopt;
  }
  if (avail < kHeaderSize + m.header.payload_len) return std::nullopt;
  m.payload.assign(p + kHeaderSize, p + kHeaderSize + m.header.payload_len);
  pos_ += kHeaderSize + m.header.payload_len;
  return m;
}

}  // namespace nvr::media
