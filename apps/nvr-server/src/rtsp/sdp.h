#pragma once
// DESCRIBE 의 SDP 에서 수집에 필요한 것만 읽는다: m= · a=rtpmap · a=fmtp · a=control · a=framerate.
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "nvrcore/nal.h"
#include "nvrcore/types.h"

namespace nvr::server::rtsp {

struct SdpMedia {
  std::string media;  // "video" | "audio" | …
  int payload_type = -1;
  std::string encoding;  // rtpmap 인코딩 이름(대문자, 예 "H264")
  int clock_rate = 0;
  std::map<std::string, std::string> fmtp;  // 키는 소문자
  std::string control;
  double framerate = 0;

  nvr::Codec codec() const;
  // H.264 sprop-parameter-sets · H.265 sprop-vps/sps/pps
  nvr::nal::ParamSets paramSets() const;
};

struct SdpSession {
  std::string control;  // 세션 수준 a=control
  std::vector<SdpMedia> media;
  // 첫 H.264 · H.265 비디오 트랙
  const SdpMedia* video() const;
};

// v= · m= 가 없으면 nullopt
std::optional<SdpSession> parseSdp(std::string_view sdp);

// a=control 을 base(Content-Base → Content-Location → 요청 URL)에 맞춰 절대 URL 로. 비었거나 "*" 이면 base.
std::string resolveControl(std::string_view base, std::string_view control);

}  // namespace nvr::server::rtsp
