#pragma once
// 서버 · 저장 · 클라이언트가 함께 쓰는 미디어 기본 형식(계약 2).
#include <cstdint>
#include <string_view>
#include <vector>

namespace nvr {

// 값은 .nvb 레코드의 codec 바이트(PRD R2.2)와 Media FRAME 의 codec 바이트(R13)에 그대로 쓴다.
enum class Codec : uint8_t {
  Unknown = 0,
  H264 = 1,
  H265 = 2,
  MJPEG = 3,
  AAC = 16,
  G711U = 17,
  G711A = 18,
  META = 32,
};

enum class Track : uint8_t { Video = 0, Audio = 1, Metadata = 2 };

// data 는 Annex-B 액세스 유닛이고, key 면 앞에 SPS/PPS(/VPS)가 붙어 있다.
struct Frame {
  int64_t ts_us = 0;
  bool key = false;
  Codec codec = Codec::Unknown;
  Track track = Track::Video;
  std::vector<uint8_t> data;
  bool discontinuity = false;
  // 이 AU 의 마지막 RTP 패킷 수신 시각 — 서버 단조 시계(nvr::monotonicUs). 0 = 모름(LiveHub 가 도착 시각으로 채운다).
  int64_t rx_us = 0;
  // 서버 시계가 NTP 와 맞지 않은 동안 받은 프레임(PRD R2 · 레코드 CLOCK_UNSYNCED). 채우는 쪽은 수집 · 녹화다.
  bool clock_unsynced = false;
};

// extradata 는 Annex-B VPS/SPS/PPS 이다.
struct StreamParams {
  Codec codec = Codec::Unknown;
  int width = 0, height = 0;
  double fps = 0;
  std::vector<uint8_t> extradata;
};

// "h264"|"h265"|"mjpeg"|"aac"|"g711u"|"g711a"|"meta", 모르면 "".
const char* codecName(Codec c);
Codec codecFromName(std::string_view name);

}  // namespace nvr
