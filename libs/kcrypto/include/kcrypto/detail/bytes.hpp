// 바이트 순서 도우미(kcrypto 내부용).
#pragma once

#include <cstddef>
#include <cstdint>

namespace kcrypto {

// 최적화로 지워지지 않는 버퍼 지우기(volatile). C API kc_secure_zero 도 이것을 부른다 —
// 알고리즘 코드가 모듈 경계(공개 C 함수)에 기대지 않게 내부 함수로 둔다.
void secureZero(void* p, size_t n);

}  // namespace kcrypto

namespace kcrypto::detail {

inline uint32_t loadBe32(const uint8_t* p) {
  return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | uint32_t{p[3]};
}
inline void storeBe32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v >> 24);
  p[1] = static_cast<uint8_t>(v >> 16);
  p[2] = static_cast<uint8_t>(v >> 8);
  p[3] = static_cast<uint8_t>(v);
}
inline uint32_t loadLe32(const uint8_t* p) {
  return uint32_t{p[0]} | (uint32_t{p[1]} << 8) | (uint32_t{p[2]} << 16) | (uint32_t{p[3]} << 24);
}
inline void storeLe32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
  p[2] = static_cast<uint8_t>(v >> 16);
  p[3] = static_cast<uint8_t>(v >> 24);
}
inline uint64_t loadBe64(const uint8_t* p) {
  return (uint64_t{loadBe32(p)} << 32) | loadBe32(p + 4);
}
inline void storeBe64(uint8_t* p, uint64_t v) {
  storeBe32(p, static_cast<uint32_t>(v >> 32));
  storeBe32(p + 4, static_cast<uint32_t>(v));
}
inline uint32_t rotl32(uint32_t x, unsigned n) {
  n &= 31;
  return n ? (x << n) | (x >> (32 - n)) : x;
}
inline uint32_t rotr32(uint32_t x, unsigned n) {
  n &= 31;
  return n ? (x >> n) | (x << (32 - n)) : x;
}

}  // namespace kcrypto::detail
