#include "nvrexport/mux_protocol.h"

#include <cstring>
#include <utility>

#include <nlohmann/json.hpp>

namespace nvr::exports::nvmx {
namespace {

constexpr uint8_t kMagic[4] = {'N', 'V', 'M', 'X'};
constexpr size_t kFrameHead = 10;  // i64 ts_us · u8 track · u8 flags

void putLe(std::vector<uint8_t>& out, uint64_t v, int bytes) {
  for (int i = 0; i < bytes; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
}

uint64_t getLe(const uint8_t* p, int bytes) {
  uint64_t v = 0;
  for (int i = 0; i < bytes; ++i) v |= uint64_t{p[i]} << (8 * i);
  return v;
}

BeginFile parseBegin(const std::vector<uint8_t>& payload) {
  const auto j = nlohmann::json::parse(payload.begin(), payload.end(), nullptr, false);
  if (!j.is_object()) throw ProtocolError("BEGIN_FILE 이 JSON 객체가 아니다");
  auto field = [&](const char* k, auto pred) -> const nlohmann::json& {
    const auto it = j.find(k);
    if (it == j.end() || !pred(*it)) throw ProtocolError(std::string("BEGIN_FILE 의 ") + k + " 가 없거나 형식이 틀리다");
    return *it;
  };
  auto integer = [](const nlohmann::json& v) { return v.is_number_integer(); };
  auto string = [](const nlohmann::json& v) { return v.is_string(); };
  BeginFile b;
  b.n = field("n", integer).get<int>();
  b.name = field("name", string).get<std::string>();
  // 출력 폴더 밖을 가리키는 이름은 받지 않는다(PRD R22.5 NVMX/1 표).
  if (!safeFileName(b.name)) throw ProtocolError("BEGIN_FILE 의 name 이 파일 이름이 아니다(경로 · 드라이브 · .. · 제어 문자)");
  const auto codec = field("codec", string).get<std::string>();
  b.codec = nvr::codecFromName(codec);
  if (b.codec != nvr::Codec::H264 && b.codec != nvr::Codec::H265)
    throw ProtocolError("BEGIN_FILE 의 codec 은 h264 · h265 만: " + codec);
  b.creation_time_us = field("creation_time_us", integer).get<int64_t>();
  b.camera = field("camera", string).get<std::string>();
  b.subtitles = field("subtitles", [](const nlohmann::json& v) { return v.is_boolean(); }).get<bool>();
  b.watermark = field("watermark", string).get<std::string>();
  if (b.watermark != "subtitle" && b.watermark != "none")
    throw ProtocolError("BEGIN_FILE 의 watermark 는 subtitle · none 만: " + b.watermark);
  b.watermark_text = field("watermark_text", string).get<std::string>();
  b.tz_offset_min = field("tz_offset_min", integer).get<int>();
  return b;
}

}  // namespace

bool safeFileName(std::string_view name) {
  if (name.empty() || name.find("..") != std::string_view::npos) return false;
  for (const char c : name) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7F || c == '/' || c == '\\' || c == ':') return false;
  }
  return true;
}

Writer::Writer(Sink sink) : sink_(std::move(sink)) {
  std::vector<uint8_t> head(std::begin(kMagic), std::end(kMagic));
  putLe(head, kVersion, 2);
  putLe(head, 0, 2);
  sink_(head);
}

void Writer::message(MsgType type, std::span<const uint8_t> payload) {
  if (payload.size() > kMaxMessage) throw ProtocolError("NVMX 메시지가 16 MiB 를 넘는다");
  std::vector<uint8_t> head;
  putLe(head, static_cast<uint8_t>(type), 1);
  putLe(head, payload.size(), 4);
  sink_(head);
  if (!payload.empty()) sink_(payload);
}

void Writer::beginFile(const BeginFile& b) {
  if (in_file_ || ended_) throw ProtocolError("BEGIN_FILE 순서가 틀리다");
  if (!safeFileName(b.name)) throw ProtocolError("BEGIN_FILE 의 name 이 파일 이름이 아니다(경로 · 드라이브 · .. · 제어 문자)");
  const nlohmann::json j{{"n", b.n},
                         {"name", b.name},
                         {"codec", nvr::codecName(b.codec)},
                         {"creation_time_us", b.creation_time_us},
                         {"camera", b.camera},
                         {"subtitles", b.subtitles},
                         {"watermark", b.watermark},
                         {"watermark_text", b.watermark_text},
                         {"tz_offset_min", b.tz_offset_min}};
  const std::string s = j.dump();
  message(MsgType::BeginFile, {reinterpret_cast<const uint8_t*>(s.data()), s.size()});
  in_file_ = true;
}

void Writer::frame(const ExportFrame& f) {
  if (!in_file_) throw ProtocolError("FRAME 은 BEGIN_FILE 과 END_FILE 사이에만 온다");
  std::vector<uint8_t> p;
  p.reserve(kFrameHead + f.annexb.size());
  putLe(p, static_cast<uint64_t>(f.ts_us), 8);
  putLe(p, f.track, 1);
  putLe(p, (f.key ? kFlagKey : 0) | (f.discontinuity ? kFlagDiscontinuity : 0), 1);
  p.insert(p.end(), f.annexb.begin(), f.annexb.end());
  message(MsgType::Frame, p);
}

void Writer::endFile() {
  if (!in_file_) throw ProtocolError("END_FILE 앞에 BEGIN_FILE 이 없다");
  message(MsgType::EndFile, {});
  in_file_ = false;
}

void Writer::end() {
  if (in_file_ || ended_) throw ProtocolError("END 순서가 틀리다");
  message(MsgType::End, {});
  ended_ = true;
}

Reader::Reader(Source source) : source_(std::move(source)) {}

void Reader::readExact(uint8_t* buf, size_t n, const char* what) {
  for (size_t got = 0; got < n;) {
    const size_t r = source_(buf + got, n - got);
    if (r == 0) throw ProtocolError(std::string("NVMX 입력이 ") + what + " 에서 끊겼다");
    got += r;
  }
}

Message Reader::next() {
  if (ended_) throw ProtocolError("END 뒤에 읽으려 했다");
  if (!header_read_) {
    uint8_t h[8];
    readExact(h, sizeof h, "머리");
    if (std::memcmp(h, kMagic, 4) != 0) throw ProtocolError("NVMX 머리가 아니다");
    if (getLe(h + 4, 2) != kVersion || getLe(h + 6, 2) != 0) throw ProtocolError("모르는 NVMX 판");
    header_read_ = true;
  }
  uint8_t mh[5];
  readExact(mh, sizeof mh, "메시지 머리");
  const auto len = static_cast<uint32_t>(getLe(mh + 1, 4));
  if (len > kMaxMessage) throw ProtocolError("NVMX 메시지가 16 MiB 를 넘는다");
  if (mh[0] > static_cast<uint8_t>(MsgType::EndFile)) throw ProtocolError("모르는 NVMX 메시지 " + std::to_string(mh[0]));
  // 길이를 믿고 미리 잡지 않도록 순서 · 빈 payload 규칙을 읽기 전에 본다.
  Message m;
  m.type = static_cast<MsgType>(mh[0]);
  const bool order_ok = m.type == MsgType::BeginFile || m.type == MsgType::End ? !in_file_ : in_file_;
  if (!order_ok) throw ProtocolError("NVMX 메시지 순서가 틀리다");
  if ((m.type == MsgType::End || m.type == MsgType::EndFile) && len != 0)
    throw ProtocolError("END · END_FILE 의 payload 는 비어야 한다");
  if (m.type == MsgType::Frame && len < kFrameHead) throw ProtocolError("FRAME 이 짧다");
  std::vector<uint8_t> payload(len);
  readExact(payload.data(), len, "payload");

  switch (m.type) {
    case MsgType::BeginFile:
      m.begin = parseBegin(payload);
      codec_ = m.begin.codec;
      in_file_ = true;
      break;
    case MsgType::Frame:
      m.frame.ts_us = static_cast<int64_t>(getLe(payload.data(), 8));
      m.frame.track = payload[8];
      m.frame.key = (payload[9] & kFlagKey) != 0;
      m.frame.discontinuity = (payload[9] & kFlagDiscontinuity) != 0;
      m.frame.codec = codec_;
      m.frame.annexb.assign(payload.begin() + kFrameHead, payload.end());
      break;
    case MsgType::EndFile:
      in_file_ = false;
      break;
    case MsgType::End: {
      uint8_t extra;
      if (source_(&extra, 1) != 0) throw ProtocolError("END 뒤에 바이트가 있다");
      ended_ = true;
      break;
    }
  }
  return m;
}

}  // namespace nvr::exports::nvmx
