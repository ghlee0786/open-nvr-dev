// HMAC-SHA256(RFC 2104) · PBKDF2-HMAC-SHA256(RFC 8018) · KBKDF(NIST SP 800-108 카운터 모드). kcrypto 내부와 kcrypto 시험만 쓴다.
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

// SP 800-108 카운터 모드 KBKDF, PRF = HMAC-SHA256, 카운터 i(1부터)를 32비트 빅 엔디언으로 고정 입력 앞에 둔다:
// K(i) = HMAC(key, [i]_32 || fixed). CAVP 벡터(CTRLOCATION=BEFORE_FIXED, RLEN=32_BITS)는 fixed 를 통째로 준다.
void kbkdfHmacSha256Fixed(const uint8_t* key, size_t keyLen, const uint8_t* fixed, size_t fixedLen, uint8_t* out,
                          size_t outLen);
// 고정 입력을 SP 800-108 5절의 권고 형식 Label || 0x00 || Context || [L]_32(L = outLen × 8 비트)로 만들어 유도한다.
// outLen × 8 이 32비트에 들어가야 한다(호출자가 확인).
void kbkdfHmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* label, size_t labelLen, const uint8_t* context,
                     size_t contextLen, uint8_t* out, size_t outLen);

}  // namespace kcrypto
