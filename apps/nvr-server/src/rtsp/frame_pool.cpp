#include "rtsp/frame_pool.h"

namespace nvr::server::rtsp {

std::vector<uint8_t> FramePool::acquire() {
  {
    std::lock_guard lk(mu_);
    if (!free_.empty()) {
      std::vector<uint8_t> buf = std::move(free_.back());
      free_.pop_back();
      return buf;
    }
  }
  std::vector<uint8_t> buf;
  buf.reserve(buffer_bytes_);
  return buf;
}

void FramePool::release(std::vector<uint8_t>&& buf) {
  if (buf.capacity() < buffer_bytes_) return;  // 풀에서 온 버퍼가 아니다
  buf.clear();
  std::lock_guard lk(mu_);
  if (free_.size() < max_free_) free_.push_back(std::move(buf));
}

std::shared_ptr<const nvr::Frame> FramePool::share(nvr::Frame&& frame) {
  std::weak_ptr<FramePool> pool = weak_from_this();
  return std::shared_ptr<const nvr::Frame>(new nvr::Frame(std::move(frame)), [pool](const nvr::Frame* f) {
    if (auto p = pool.lock()) p->release(std::move(const_cast<nvr::Frame*>(f)->data));
    delete f;
  });
}

size_t FramePool::freeCount() const {
  std::lock_guard lk(mu_);
  return free_.size();
}

}  // namespace nvr::server::rtsp
