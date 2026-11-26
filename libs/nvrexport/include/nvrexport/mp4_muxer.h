#pragma once
// MP4 리먹스(재인코딩 없음, PRD R16) — 대상 nvrexport_mux(FFmpeg). nvr-export 만 링크한다(서버는 링크하지 않는다, R22.5).
// 프레임을 받는 대로 쓴다(전체를 메모리에 모으지 않는다 — 격리된 하위 프로세스의 메모리 상한 안에서 돈다).
// 실제 시각은 creation_time 과 자막 트랙(mov_text, 초마다 서버 표준시 "YYYY-MM-DD HH:MM:SS")에 싣는다.
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

#include "nvrcore/types.h"
#include "nvrexport/mux_protocol.h"  // ExportFrame

namespace nvr::exports {

// 입력 탓으로 MP4 를 만들 수 없음: B 프레임 · 키프레임 없음 · 파라미터셋 없음 · 해상도를 읽을 수 없음.
struct Mp4InputError : std::runtime_error {
  using std::runtime_error::runtime_error;
};
// 출력 파일을 열거나 쓰거나 닫지 못함.
struct Mp4OutputError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

struct Mp4Options {
  nvr::Codec codec = nvr::Codec::Unknown;  // Unknown 이면 첫 키프레임의 코덱
  int64_t creation_time_us = 0;            // 0 이면 첫 프레임 시각
  bool subtitles = false;                  // 자막 트랙에 실제 시각
  std::string watermark_text;              // 비어 있지 않으면 자막 트랙 · 메타데이터(comment)에 반출자 · 반출 시각
  int tz_offset_min = 0;                   // 자막 시각의 서버 표준시 − UTC(분)
};

struct Mp4Result {
  nvr::Codec codec = nvr::Codec::Unknown;
  int width = 0, height = 0;
  uint64_t frames = 0, keyframes = 0;
  int64_t start_us = 0, end_us = 0;  // 쓴 첫 · 마지막 프레임 ts_us
};

class Mp4Muxer {
 public:
  explicit Mp4Muxer(std::filesystem::path out, Mp4Options options = {});
  // finish 하지 않았으면 반쯤 쓴 파일을 지운다.
  ~Mp4Muxer();
  Mp4Muxer(const Mp4Muxer&) = delete;
  Mp4Muxer& operator=(const Mp4Muxer&) = delete;

  // 영상이 아닌 프레임 · 첫 키프레임 앞 · 다른 코덱 프레임은 버린다. 출력 파일은 첫 키프레임에서 연다.
  // pts = dts 로 쓰므로 재정렬하는 B 프레임이면 Mp4InputError(그때까지 쓴 것은 소멸자가 지운다).
  void add(const ExportFrame& f);
  Mp4Result finish();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace nvr::exports
