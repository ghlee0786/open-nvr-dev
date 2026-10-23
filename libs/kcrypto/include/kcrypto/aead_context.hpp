// kcrypto::AeadContext — C API(kcrypto.h)만으로 만든 RAII AEAD 컨텍스트(계약 1).
// 상용 검증필 모듈로 바꿀 때도 이 클래스는 C API 경계 위에서 그대로 쓴다.
// 원 키 사본을 들지 않는다(PRD R1.3) — 키는 kcrypto 컨텍스트 안의 키 스케줄로만 남는다.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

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
  // key 는 suite 길이(32 · 16바이트). 부른 쪽은 key 버퍼를 곧바로 kc_secure_zero 한다(PRD R1.3).
  AeadContext(kc_suite s, const uint8_t* key) : suite_(s) {
    if (key == nullptr) throw Error(KC_ERR_PARAM, "kcrypto::AeadContext: 빈 키");
    check(kc_aead_new(s, key, &ctx_), "kc_aead_new");
  }

  // 파일 키 컨텍스트(PRD R2.2): KBKDF(kdk, label, context) 로 suite 길이의 키를 kcrypto 안에서 유도한다.
  static AeadContext derived(kc_suite s, std::span<const uint8_t> kdk, std::string_view label,
                             std::span<const uint8_t> context) {
    kc_aead_ctx* ctx = nullptr;
    check(kc_aead_new_derived(s, kdk.data(), kdk.size(), reinterpret_cast<const uint8_t*>(label.data()), label.size(),
                              context.data(), context.size(), &ctx),
          "kc_aead_new_derived");
    return AeadContext(s, ctx);
  }

  ~AeadContext() { kc_aead_free(ctx_); }

  AeadContext(const AeadContext&) = delete;
  AeadContext& operator=(const AeadContext&) = delete;

  AeadContext(AeadContext&& o) noexcept : ctx_(o.ctx_), suite_(o.suite_) { o.ctx_ = nullptr; }

  AeadContext& operator=(AeadContext&& o) noexcept {
    if (this != &o) {
      kc_aead_free(ctx_);
      ctx_ = o.ctx_;
      suite_ = o.suite_;
      o.ctx_ = nullptr;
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

  // 옛 .nvb header_mac 용 어댑터 — 원 키를 들지 않게 되어 HMAC-SHA256(키, m) 과 값이 다르다. 대신 이 컨텍스트로
  // 만든 결정적 MAC 을 낸다: SHA-256("kcrypto-compat-mac" ‖ m) 앞 24바이트를 논스 두 개(12바이트씩)로 쓰고,
  // 빈 평문 · AAD = m 의 GCM 태그 두 개를 이어 32바이트. 논스가 m 에서 정해지므로 한 논스는 같은 입력에만
  // 다시 쓰인다(GHASH 키가 드러나지 않는다). 파일 키 · 헤더 태그 방식(카드 S1)으로 바꾼 뒤 지운다(c38).
  [[deprecated("원 키를 들지 않는다 — 파일 키(AeadContext::derived) · 헤더 태그로 바꾼다")]]
  kc_rc hmacSha256(const uint8_t* m, size_t n, uint8_t out[32]) const {
    if (ctx_ == nullptr || out == nullptr || (n > 0 && m == nullptr)) return KC_ERR_PARAM;
    static constexpr char kDomain[] = "kcrypto-compat-mac";
    std::vector<uint8_t> in(kDomain, kDomain + sizeof(kDomain) - 1);
    if (n > 0) in.insert(in.end(), m, m + n);
    uint8_t d[32];
    kc_rc rc = kc_sha256(in.data(), in.size(), d);
    if (rc == KC_OK) rc = kc_aead_seal(ctx_, d, m, n, nullptr, 0, nullptr, out);
    if (rc == KC_OK) rc = kc_aead_seal(ctx_, d + 12, m, n, nullptr, 0, nullptr, out + 16);
    return rc;
  }

 private:
  AeadContext(kc_suite s, kc_aead_ctx* ctx) noexcept : ctx_(ctx), suite_(s) {}

  static void check(kc_rc rc, const char* what) {
    if (rc == KC_OK) return;
    const char* why = kc_last_error();
    throw Error(rc, std::string("kcrypto::AeadContext: ") + what + " 실패(rc=" + std::to_string(rc) + ")" +
                        (why[0] != '\0' ? std::string(" — ") + why : std::string()));
  }

  kc_aead_ctx* ctx_ = nullptr;
  kc_suite suite_;
};

}  // namespace kcrypto
