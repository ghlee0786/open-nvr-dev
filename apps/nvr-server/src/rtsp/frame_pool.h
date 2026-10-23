#pragma once
// 프레임 버퍼 풀(PRD R18 — 복사 · 할당 최소화). 같은 크기로 미리 잡은 버퍼(vector)를 돌려 쓰고,
// 참조 카운트 프레임의 마지막 참조가 사라지면 버퍼가 풀로 돌아온다.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "nvrcore/types.h"

namespace nvr::server::rtsp {

class FramePool : public std::enable_shared_from_this<FramePool> {
 public:
  // buffer_bytes: 새 버퍼를 미리 잡는 크기(더 큰 AU 면 버퍼가 커진 채로 돌아온다). max_free: 쥐고 있을 빈 버퍼 수.
  // 카메라 채널마다 하나씩 있으므로 기본값은 작게 둔다(256 KiB × 8).
  explicit FramePool(size_t buffer_bytes = 256 * 1024, size_t max_free = 8)
      : buffer_bytes_(buffer_bytes), max_free_(max_free) {}

  // 비어 있고 capacity 가 buffer_bytes 이상인 버퍼
  std::vector<uint8_t> acquire();
  // 어느 스레드에서 불러도 된다. 넘치면 버린다.
  void release(std::vector<uint8_t>&& buf);
  // 프레임을 참조 카운트로 감싼다. 마지막 참조가 사라질 때 data 버퍼를 이 풀로 돌려준다(풀이 먼저 없어져도 안전).
  std::shared_ptr<const nvr::Frame> share(nvr::Frame&& frame);
  size_t freeCount() const;

 private:
  const size_t buffer_bytes_, max_free_;
  mutable std::mutex mu_;
  std::vector<std::vector<uint8_t>> free_;
};

}  // namespace nvr::server::rtsp
