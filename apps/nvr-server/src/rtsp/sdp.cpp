#include "rtsp/sdp.h"

#include <cctype>
#include <charconv>
#include <cstdlib>

#include "nvrcore/encoding.h"
#include "rtsp/rtsp_message.h"

namespace nvr::server::rtsp {

namespace {

std::string_view trim(std::string_view s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
  return s;
}

int toInt(std::string_view s, int def = -1) {
  s = trim(s);
  int v = def;
  auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
  return ec == std::errc() ? v : def;
}

// sprop-* 목록(쉼표로 나눈 base64)을 디코딩한 바이트를 total 에 더한다. 하나라도 kMaxSdpParamSet 을 넘으면 false.
// 디코딩되지 않는 조각은 paramSets() 도 버리므로 세지 않는다.
bool addParamSetBytes(std::string_view list, size_t& total) {
  size_t pos = 0;
  for (;;) {
    size_t comma = list.find(',', pos);
    auto nal = nvr::base64Decode(list.substr(pos, comma == std::string_view::npos ? std::string_view::npos : comma - pos));
    if (nal) {
      if (nal->size() > kMaxSdpParamSet) return false;
      total += nal->size();
    }
    if (comma == std::string_view::npos) return true;
    pos = comma + 1;
  }
}

std::vector<uint8_t> firstBase64(const std::string& list) {
  std::string first = list.substr(0, list.find(','));
  auto v = nvr::base64Decode(first);
  return v ? *v : std::vector<uint8_t>{};
}

}  // namespace

nvr::Codec SdpMedia::codec() const {
  if (encoding == "H264") return nvr::Codec::H264;
  if (encoding == "H265" || encoding == "HEVC") return nvr::Codec::H265;
  if (encoding == "JPEG" || payload_type == 26) return nvr::Codec::MJPEG;
  return nvr::Codec::Unknown;
}

nvr::nal::ParamSets SdpMedia::paramSets() const {
  nvr::nal::ParamSets ps;
  auto get = [&](const char* k) {
    auto it = fmtp.find(k);
    return it == fmtp.end() ? std::string() : it->second;
  };
  if (codec() == nvr::Codec::H264) {
    std::string sets = get("sprop-parameter-sets");
    size_t pos = 0;
    while (pos <= sets.size()) {
      size_t comma = sets.find(',', pos);
      auto nal = nvr::base64Decode(std::string_view(sets).substr(pos, comma == std::string::npos ? std::string::npos
                                                                                              : comma - pos));
      if (nal && !nal->empty()) {
        int type = (*nal)[0] & 0x1F;
        if (type == 7) ps.sps = std::move(*nal);
        else if (type == 8) ps.pps = std::move(*nal);
      }
      if (comma == std::string::npos) break;
      pos = comma + 1;
    }
  } else if (codec() == nvr::Codec::H265) {
    ps.vps = firstBase64(get("sprop-vps"));
    ps.sps = firstBase64(get("sprop-sps"));
    ps.pps = firstBase64(get("sprop-pps"));
  }
  return ps;
}

const SdpMedia* SdpSession::video() const {
  for (const auto& m : media)
    if (m.media == "video" && (m.codec() == nvr::Codec::H264 || m.codec() == nvr::Codec::H265)) return &m;
  return nullptr;
}

std::optional<SdpSession> parseSdp(std::string_view sdp) {
  SdpSession s;
  bool have_v = false;
  SdpMedia* cur = nullptr;
  size_t pos = 0;
  while (pos < sdp.size()) {
    size_t eol = sdp.find('\n', pos);
    std::string_view line = sdp.substr(pos, eol == std::string_view::npos ? std::string_view::npos : eol - pos);
    pos = eol == std::string_view::npos ? sdp.size() : eol + 1;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.size() > kMaxSdpLine) return std::nullopt;
    line = trim(line);
    if (line.size() < 2 || line[1] != '=') continue;
    const char type = line[0];
    std::string_view val = line.substr(2);
    if (type == 'v') {
      have_v = true;
    } else if (type == 'm') {
      if (s.media.size() == kMaxSdpMedia) return std::nullopt;
      // m=<media> <port> <proto> <fmt> … — 첫 fmt 를 쓴다
      std::string_view parts[4], rest = val;
      for (auto& part : parts) {
        size_t sp = rest.find(' ');
        part = rest.substr(0, sp);
        rest = sp == std::string_view::npos ? std::string_view{} : trim(rest.substr(sp + 1));
      }
      SdpMedia m;
      m.media = std::string(parts[0]);
      m.payload_type = toInt(parts[3]);
      s.media.push_back(std::move(m));
      cur = &s.media.back();
    } else if (type == 'a') {
      size_t colon = val.find(':');
      std::string_view name = val.substr(0, colon);
      std::string_view arg = colon == std::string_view::npos ? std::string_view{} : trim(val.substr(colon + 1));
      if (name == "control") {
        (cur ? cur->control : s.control) = std::string(arg);
      } else if (!cur) {
        continue;
      } else if (name == "rtpmap") {
        // 96 H264/90000
        size_t sp = arg.find(' ');
        if (sp == std::string_view::npos || toInt(arg.substr(0, sp)) != cur->payload_type) continue;
        std::string_view enc = trim(arg.substr(sp + 1));
        size_t slash = enc.find('/');
        cur->encoding = std::string(enc.substr(0, slash));
        for (auto& c : cur->encoding) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (slash != std::string_view::npos) {
          std::string_view rate = enc.substr(slash + 1);
          cur->clock_rate = toInt(rate.substr(0, rate.find('/')), 0);
        }
      } else if (name == "fmtp") {
        size_t sp = arg.find(' ');
        if (sp == std::string_view::npos || toInt(arg.substr(0, sp)) != cur->payload_type) continue;
        std::string_view params = arg.substr(sp + 1);
        size_t p = 0;
        while (p < params.size()) {
          size_t semi = params.find(';', p);
          std::string_view kv =
              trim(params.substr(p, semi == std::string_view::npos ? std::string_view::npos : semi - p));
          p = semi == std::string_view::npos ? params.size() : semi + 1;
          size_t eq = kv.find('=');  // 값의 base64 '=' 채움을 지키도록 첫 '=' 에서만 나눈다
          if (eq == std::string_view::npos) continue;
          std::string key(trim(kv.substr(0, eq)));
          for (auto& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
          cur->fmtp[key] = std::string(trim(kv.substr(eq + 1)));
        }
      } else if (name == "framerate") {
        cur->framerate = std::strtod(std::string(arg).c_str(), nullptr);
      }
    }
  }
  // 정적 페이로드 26(JPEG)은 rtpmap 이 없을 수 있다.
  for (auto& m : s.media)
    if (m.payload_type == 26 && m.encoding.empty()) {
      m.encoding = "JPEG";
      m.clock_rate = 90000;
    }
  if (!have_v || s.media.empty()) return std::nullopt;
  for (const auto& m : s.media) {
    size_t total = 0;
    for (const char* k : {"sprop-parameter-sets", "sprop-vps", "sprop-sps", "sprop-pps"})
      if (auto it = m.fmtp.find(k); it != m.fmtp.end() && !addParamSetBytes(it->second, total)) return std::nullopt;
    if (total > kMaxSdpParamSetsTotal) return std::nullopt;
  }
  return s;
}

std::string resolveControl(std::string_view base, std::string_view control) {
  if (control.empty() || control == "*") return std::string(base);
  std::string_view lead = control.substr(0, 8);
  if (iequals(lead.substr(0, 7), "rtsp://") || iequals(lead, "rtsps://")) return std::string(control);
  // RFC 2326 은 RFC 1808 상대 URL 규칙(마지막 경로 조각 대체)을 말하지만, 카메라들은 base 뒤에 잇는 것을 기대한다
  // (ffmpeg · live555 와 같은 해석).
  std::string out(base);
  if (out.empty() || out.back() != '/') out += '/';
  if (control.front() == '/') control.remove_prefix(1);
  return out + std::string(control);
}

}  // namespace nvr::server::rtsp
