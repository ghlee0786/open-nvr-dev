#pragma once
// FFmpeg avcodec H.264/H.265 디코더 하나(PRD R18.3-1). 스레드 안전하지 않다 — LivePipeline 의 디코딩 스레드만 쓴다.
// 하드웨어(D3D11VA)를 먼저 시도하고, 장치를 못 만들거나 get_format 이 D3D11 을 내주지 않으면 소프트웨어로 연다.
// 하드웨어 프레임은 av_hwframe_transfer_data 로 NV12(또는 P010 → BGRA 변환)로 내려받는다(복사 경로).
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <QByteArray>
#include <QString>

#include "nvrcore/types.h"
#include "video/video_frame.h"

namespace nvr::client::video {

class VideoDecoder {
 public:
  // 시험이 하드웨어 실패를 흉내 낼 때 쓴다.
  enum class HwFault { None, OpenFails, DecodeFails };

  VideoDecoder();
  ~VideoDecoder();
  VideoDecoder(const VideoDecoder&) = delete;
  VideoDecoder& operator=(const VideoDecoder&) = delete;

  // extradata 는 Annex-B (VPS) SPS PPS(비어도 된다 — 키 프레임 앞에 붙어 온다). 실패하면 false + error.
  bool open(nvr::Codec codec, const QByteArray& extradata, bool prefer_hw, QString* error);
  void close();
  bool isOpen() const;
  // AU 하나를 넣고 나온 프레임을 out 에 더한다(LOW_DELAY · B 프레임 없음이면 바로 1장). 실패하면 false + error.
  bool decode(const uint8_t* data, size_t size, int64_t ts_us, std::vector<std::shared_ptr<VideoFrame>>& out,
              QString* error);
  // 지금 하드웨어로 디코딩하고 있는지(get_format 이 소프트웨어를 고르면 false 로 바뀐다)
  bool hardware() const;
  // 예: "h264 D3D11VA" · "hevc SW"
  QString name() const;
  void setHwFault(HwFault fault);

 private:
  struct Impl;
  std::unique_ptr<Impl> d_;
};

}  // namespace nvr::client::video
