#pragma once
// 디코딩된 프레임과 최신 프레임 슬롯(계약 9).
#include <cstdint>
#include <memory>
#include <mutex>

#include <QByteArray>
#include <QImage>

#include "common/media_types.h"

namespace nvr::client::video {

struct VideoFrame {
  int width = 0, height = 0;
  // NV12: planes[0]=Y · [1]=UV, YUV420P: Y · U · V, BGRA: planes[0] 만
  enum class Format { NV12, YUV420P, BGRA } format = Format::YUV420P;
  QByteArray planes[3];
  int strides[3]{};
  int64_t ts_us = 0;
  FrameTiming timing;
};

// 최신 프레임 하나만 보관한다(스레드 안전). 새 프레임이 오면 이전 것은 버린다 — 표시가 밀려도 쌓이지 않는다.
class FrameSlot {
 public:
  // nullptr 을 넣으면 비운다(reset). serial 은 그래도 오른다.
  void put(std::shared_ptr<const VideoFrame> frame);
  std::shared_ptr<const VideoFrame> latest() const;
  // put 마다 1씩 오른다 — 표시 쪽이 새 프레임인지 판단한다.
  uint64_t serial() const;

 private:
  mutable std::mutex mu_;
  std::shared_ptr<const VideoFrame> frame_;
  uint64_t serial_ = 0;
};

// swscale 로 RGB32 QImage 를 만든다(소프트웨어 표시 경로 · 시험). 실패하면 빈 QImage.
QImage toImage(const VideoFrame& frame);

}  // namespace nvr::client::video
