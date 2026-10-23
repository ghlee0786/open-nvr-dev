// kcrypto::AeadContext — C API(kcrypto.h)만으로 만든 RAII AEAD 컨텍스트(계약 1).
// 상용 검증필 모듈로 바꿀 때도 이 클래스는 C API 경계 위에서 그대로 쓴다.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include <kcrypto/kcrypto.h>

namespace kcrypto {

class Error : public std::runtime_error {
 public:
  Error(kc_rc rc, const std::string& what) : std::runtime_error(what), rc_(rc) {}
  kc_rc rc() const noexcept { return rc_; }

 private:
  kc_rc rc_;
};

class AeadContext {
 public:
  AeadContext(kc_suite s, const uint8_t* key) : suite_(s), keyLen_(keyLength(s)) {
    if (keyLen_ == 0 || key == nullptr) throw Error(KC_ERR_PARAM, "kcrypto::AeadContext: 알 수 없는 suite 또는 빈 키");
    const kc_rc rc = kc_aead_new(s, key, &ctx_);
    if (rc != KC_OK) {
      const char* why = kc_last_error();
      throw Error(rc, std::string("kcrypto::AeadContext: kc_aead_new 실패(rc=") + std::to_string(rc) + ")" +
                          (why[0] != '\0' ? std::string(" — ") + why : std::string()));
    }
    std::memcpy(key_, key, keyLen_);
  }

  ~AeadContext() { reset(); }

  AeadContext(const AeadContext&) = delete;
  AeadContext& operator=(const AeadContext&) = delete;

  AeadContext(AeadContext&& o) noexcept : ctx_(o.ctx_), suite_(o.suite_), keyLen_(o.keyLen_) {
    std::memcpy(key_, o.key_, sizeof(key_));
    o.ctx_ = nullptr;
    kc_secure_zero(o.key_, sizeof(o.key_));
    o.keyLen_ = 0;
  }

  AeadContext& operator=(AeadContext&& o) noexcept {
    if (this != &o) {
      reset();
      ctx_ = o.ctx_;
      suite_ = o.suite_;
      keyLen_ = o.keyLen_;
      std::memcpy(key_, o.key_, sizeof(key_));
      o.ctx_ = nullptr;
      kc_secure_zero(o.key_, sizeof(o.key_));
      o.keyLen_ = 0;
    }
    return *this;
  }

  // 옮겨진 뒤의 객체에서 부르면 KC_ERR_PARAM.
  kc_rc seal(const uint8_t nonce[12], const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out,
             uint8_t tag[16]) {
    return kc_aead_seal(ctx_, nonce, aad, aadn, in, n, out, tag);
  }
  kc_rc open(const uint8_t nonce[12], const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out,
             const uint8_t tag[16]) {
    return kc_aead_open(ctx_, nonce, aad, aadn, in, n, out, tag);
  }

  kc_suite suite() const { return suite_; }

  // 생성 때 받은 키로 HMAC-SHA256(.nvb header_mac 용).
  kc_rc hmacSha256(const uint8_t* m, size_t n, uint8_t out[32]) const {
    if (ctx_ == nullptr) return KC_ERR_PARAM;
    return kc_hmac_sha256(key_, keyLen_, m, n, out);
  }

 private:
  static size_t keyLength(kc_suite s) {
    switch (s) {
      case KC_SUITE_ARIA256_GCM:
      case KC_SUITE_LEA256_GCM:
        return 32;
      case KC_SUITE_ARIA128_GCM:
      case KC_SUITE_LEA128_GCM:
        return 16;
    }
    return 0;
  }

  void reset() noexcept {
    kc_aead_free(ctx_);
    ctx_ = nullptr;
    kc_secure_zero(key_, sizeof(key_));
    keyLen_ = 0;
  }

  kc_aead_ctx* ctx_ = nullptr;
  kc_suite suite_;
  size_t keyLen_;
  uint8_t key_[32] = {};
};

}  // namespace kcrypto
