// HMAC_DRBG(SHA-256, NIST SP 800-90A 10.1.2) — 예측 내성 없음. kcrypto 내부와 kcrypto 시험만 쓴다.
// 엔트로피를 모으는 일과 연속 출력 시험은 모듈(kc_random)이 한다 — 이 클래스는 결정적 알고리즘만.
#pragma once

#include <cstddef>
#include <cstdint>

namespace kcrypto {

class HmacDrbg {
 public:
  static constexpr uint64_t kReseedInterval = uint64_t{1} << 48;  // SP 800-90A 표 2 최대값
  static constexpr size_t kMaxRequest = 1 << 16;                 // 2^19 비트

  HmacDrbg() = default;
  HmacDrbg(const HmacDrbg&) = delete;
  HmacDrbg& operator=(const HmacDrbg&) = delete;
  ~HmacDrbg() { clear(); }

  void instantiate(const uint8_t* entropy, size_t entropyLen, const uint8_t* nonce, size_t nonceLen,
                   const uint8_t* pers, size_t persLen);
  void reseed(const uint8_t* entropy, size_t entropyLen, const uint8_t* addl, size_t addlLen);
  // 재시드가 필요하거나(카운터 초과) n 이 kMaxRequest 를 넘으면 아무것도 쓰지 않고 false.
  bool generate(uint8_t* out, size_t n, const uint8_t* addl = nullptr, size_t addlLen = 0);
  uint64_t reseedCounter() const { return counter_; }
  bool instantiated() const { return counter_ != 0; }
  void clear();

 private:
  void update(const uint8_t* a, size_t an, const uint8_t* b, size_t bn, const uint8_t* c, size_t cn);

  uint8_t k_[32] = {};
  uint8_t v_[32] = {};
  uint64_t counter_ = 0;
};

}  // namespace kcrypto
