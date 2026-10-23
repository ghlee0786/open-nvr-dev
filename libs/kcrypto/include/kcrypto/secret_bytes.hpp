// kcrypto::SecretBytes — 평문 키(DEK · KEK · 노드 키)를 모듈 밖에서 들 때 쓰는 버퍼(PRD R1.3 · R1.5).
// 페이지 단위로 따로 받아 VirtualLock / mlock 으로 스왑에 나가지 않게 잠그고, 이동만 되며, 소멸 때
// kc_secure_zero 로 지운 뒤 잠금을 푼다. 잠금이 거부돼도(작업 집합 · RLIMIT_MEMLOCK 한도) 버퍼는 쓰이고
// locked() 가 false 다 — 키를 못 쓰는 것보다 낫고, 제로화는 그대로 한다.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <utility>

#include <kcrypto/kcrypto.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace kcrypto {

class SecretBytes {
 public:
  SecretBytes() = default;

  // 0 으로 채운 n 바이트.
  explicit SecretBytes(size_t n) { allocate(n); }

  // p 의 n 바이트를 옮겨 담는다(원본 지우기는 호출자 몫).
  SecretBytes(const uint8_t* p, size_t n) {
    allocate(n);
    if (n > 0) std::memcpy(data_, p, n);
  }

  ~SecretBytes() { release(); }

  SecretBytes(const SecretBytes&) = delete;
  SecretBytes& operator=(const SecretBytes&) = delete;

  SecretBytes(SecretBytes&& o) noexcept
      : data_(std::exchange(o.data_, nullptr)),
        size_(std::exchange(o.size_, 0)),
        mapped_(std::exchange(o.mapped_, 0)),
        locked_(std::exchange(o.locked_, false)) {}

  SecretBytes& operator=(SecretBytes&& o) noexcept {
    if (this != &o) {
      release();
      data_ = std::exchange(o.data_, nullptr);
      size_ = std::exchange(o.size_, 0);
      mapped_ = std::exchange(o.mapped_, 0);
      locked_ = std::exchange(o.locked_, false);
    }
    return *this;
  }

  uint8_t* data() noexcept { return data_; }
  const uint8_t* data() const noexcept { return data_; }
  size_t size() const noexcept { return size_; }
  bool empty() const noexcept { return size_ == 0; }
  std::span<uint8_t> span() noexcept { return {data_, size_}; }
  std::span<const uint8_t> span() const noexcept { return {data_, size_}; }
  // 스왑에 나가지 않게 잠겼는지.
  bool locked() const noexcept { return locked_; }

 private:
  // 다른 할당과 페이지를 나눠 쓰면 잠금 해제가 남의 페이지까지 풀므로 페이지 단위로 따로 받는다.
  void allocate(size_t n) {
    if (n == 0) return;
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const size_t page = si.dwPageSize;
    mapped_ = (n + page - 1) / page * page;
    void* p = VirtualAlloc(nullptr, mapped_, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (p == nullptr) throw std::bad_alloc();
    locked_ = VirtualLock(p, mapped_) != 0;
#else
    const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    mapped_ = (n + page - 1) / page * page;
    void* p = mmap(nullptr, mapped_, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) throw std::bad_alloc();
    locked_ = mlock(p, mapped_) == 0;
#endif
    data_ = static_cast<uint8_t*>(p);
    size_ = n;
  }

  void release() noexcept {
    if (data_ == nullptr) return;
    kc_secure_zero(data_, mapped_);
#ifdef _WIN32
    if (locked_) VirtualUnlock(data_, mapped_);
    VirtualFree(data_, 0, MEM_RELEASE);
#else
    if (locked_) munlock(data_, mapped_);
    munmap(data_, mapped_);
#endif
    data_ = nullptr;
    size_ = 0;
    mapped_ = 0;
    locked_ = false;
  }

  uint8_t* data_ = nullptr;
  size_t size_ = 0;
  size_t mapped_ = 0;
  bool locked_ = false;
};

}  // namespace kcrypto
