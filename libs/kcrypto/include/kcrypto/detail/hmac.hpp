// HMAC-SHA256(RFC 2104) · PBKDF2-HMAC-SHA256(RFC 8018). kcrypto 내부와 kcrypto 시험만 쓴다.
#pragma once

#include <cstddef>
#include <cstdint>

#include <kcrypto/detail/sha256.hpp>

namespace kcrypto {

class Hmac {
 public:
  Hmac() = default;
  Hmac(const uint8_t* key, size_t keyLen) { setKey(key, keyLen); }
  Hmac(const Hmac&) = delete;
  Hmac& operator=(const Hmac&) = delete;
  ~Hmac() { clear(); }

  // ipad · opad 를 흡수한 상태를 미리 만들어 두어 같은 키로 여러 번 계산할 때 압축 2번을 아낀다.
  void setKey(const uint8_t* key, size_t keyLen);
  void update(const uint8_t* m, size_t n);
  // MAC 을 쓰고 같은 키로 다시 쓸 수 있게 처음 상태로 돌아간다.
  void final(uint8_t out[32]);
  void clear();

  static void compute(const uint8_t* key, size_t keyLen, const uint8_t* m, size_t n, uint8_t out[32]);

 private:
  Sha256 inner0_, outer0_, cur_;
};

// iter ≥ 1. outLen 은 아무 길이나(블록 단위로 이어 붙인다).
void pbkdf2Sha256(const uint8_t* pw, size_t pwLen, const uint8_t* salt, size_t saltLen, uint32_t iter, uint8_t* out,
                  size_t outLen);

}  // namespace kcrypto
