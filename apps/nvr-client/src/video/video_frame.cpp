#include "video/video_frame.h"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
extern "C" {
#include <libswscale/swscale.h>
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace nvr::client::video {

void FrameSlot::put(std::shared_ptr<const VideoFrame> frame) {
  std::shared_ptr<const VideoFrame> old;
  {
    std::lock_guard lk(mu_);
    old = std::move(frame_);
    frame_ = std::move(frame);
    ++serial_;
  }
  // 이전 프레임의 해제(평면 메모리)는 잠금 밖에서
}

std::shared_ptr<const VideoFrame> FrameSlot::latest() const {
  std::lock_guard lk(mu_);
  return frame_;
}

uint64_t FrameSlot::serial() const {
  std::lock_guard lk(mu_);
  return serial_;
}

QImage toImage(const VideoFrame& f) {
  if (f.width <= 0 || f.height <= 0) return {};
  AVPixelFormat src = AV_PIX_FMT_YUV420P;
  int planes = 3;
  switch (f.format) {
    case VideoFrame::Format::NV12: src = AV_PIX_FMT_NV12, planes = 2; break;
    case VideoFrame::Format::YUV420P: src = AV_PIX_FMT_YUV420P, planes = 3; break;
    case VideoFrame::Format::BGRA: src = AV_PIX_FMT_BGRA, planes = 1; break;
  }
  const uint8_t* src_data[4] = {};
  int src_stride[4] = {};
  for (int i = 0; i < planes; ++i) {
    if (f.planes[i].isEmpty() || f.strides[i] <= 0) return {};
    src_data[i] = reinterpret_cast<const uint8_t*>(f.planes[i].constData());
    src_stride[i] = f.strides[i];
  }
  // QImage::Format_RGB32 는 리틀 엔디언에서 B G R A 바이트 순서 = AV_PIX_FMT_BGRA(알파는 0xFF)
  QImage img(f.width, f.height, QImage::Format_RGB32);
  if (img.isNull()) return {};
  SwsContext* sws = sws_getContext(f.width, f.height, src, f.width, f.height, AV_PIX_FMT_BGRA, SWS_BILINEAR,
                                   nullptr, nullptr, nullptr);
  if (!sws) return {};
  uint8_t* dst_data[4] = {img.bits(), nullptr, nullptr, nullptr};
  int dst_stride[4] = {static_cast<int>(img.bytesPerLine()), 0, 0, 0};
  const int rows = sws_scale(sws, src_data, src_stride, 0, f.height, dst_data, dst_stride);
  sws_freeContext(sws);
  return rows == f.height ? img : QImage();
}

}  // namespace nvr::client::video
