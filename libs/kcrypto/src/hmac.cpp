#include <kcrypto/detail/hmac.hpp>

#include <cstring>
#include <vector>

#include <kcrypto/detail/bytes.hpp>

namespace kcrypto {

void Hmac::setKey(const uint8_t* key, size_t keyLen) {
  uint8_t k[64] = {};
  if (keyLen > 64) {
    Sha256::hash(key, keyLen, k);
  } else if (keyLen > 0) {
    std::memcpy(k, key, keyLen);
  }
  uint8_t pad[64];
  for (int i = 0; i < 64; ++i) pad[i] = static_cast<uint8_t>(k[i] ^ 0x36);
  inner0_.reset();
  inner0_.update(pad, 64);
  for (int i = 0; i < 64; ++i) pad[i] = static_cast<uint8_t>(k[i] ^ 0x5c);
  outer0_.reset();
  outer0_.update(pad, 64);
  cur_ = inner0_;
  secureZero(k, sizeof(k));
  secureZero(pad, sizeof(pad));
}

void Hmac::update(const uint8_t* m, size_t n) { cur_.update(m, n); }

void Hmac::final(uint8_t out[32]) {
  uint8_t ih[32];
  cur_.final(ih);
  Sha256 o = outer0_;
  o.update(ih, 32);
  o.final(out);
  secureZero(ih, sizeof(ih));
  cur_ = inner0_;
}

void Hmac::clear() {
  inner0_.clear();
  outer0_.clear();
  cur_.clear();
}

void Hmac::compute(const uint8_t* key, size_t keyLen, const uint8_t* m, size_t n, uint8_t out[32]) {
  Hmac h(key, keyLen);
  h.update(m, n);
  h.final(out);
}

void pbkdf2Sha256(const uint8_t* pw, size_t pwLen, const uint8_t* salt, size_t saltLen, uint32_t iter, uint8_t* out,
                  size_t outLen) {
  Hmac prf(pw, pwLen);
  uint8_t u[32], t[32], idx[4];
  for (uint32_t block = 1; outLen > 0; ++block) {
    detail::storeBe32(idx, block);
    prf.update(salt, saltLen);
    prf.update(idx, 4);
    prf.final(u);
    std::memcpy(t, u, 32);
    for (uint32_t i = 1; i < iter; ++i) {
      prf.update(u, 32);
      prf.final(u);
      for (int j = 0; j < 32; ++j) t[j] ^= u[j];
    }
    const size_t m = outLen < 32 ? outLen : 32;
    std::memcpy(out, t, m);
    out += m;
    outLen -= m;
  }
  secureZero(u, sizeof(u));
  secureZero(t, sizeof(t));
}

void kbkdfHmacSha256Fixed(const uint8_t* key, size_t keyLen, const uint8_t* fixed, size_t fixedLen, uint8_t* out,
                          size_t outLen) {
  Hmac prf(key, keyLen);
  uint8_t k[32], idx[4];
  for (uint32_t i = 1; outLen > 0; ++i) {
    detail::storeBe32(idx, i);
    prf.update(idx, 4);
    prf.update(fixed, fixedLen);
    prf.final(k);
    const size_t m = outLen < 32 ? outLen : 32;
    std::memcpy(out, k, m);
    out += m;
    outLen -= m;
  }
  secureZero(k, sizeof(k));
}

void kbkdfHmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* label, size_t labelLen, const uint8_t* context,
                     size_t contextLen, uint8_t* out, size_t outLen) {
  std::vector<uint8_t> fixed(labelLen + 1 + contextLen + 4);
  if (labelLen > 0) std::memcpy(fixed.data(), label, labelLen);
  fixed[labelLen] = 0x00;
  if (contextLen > 0) std::memcpy(fixed.data() + labelLen + 1, context, contextLen);
  detail::storeBe32(fixed.data() + labelLen + 1 + contextLen, static_cast<uint32_t>(outLen * 8));
  kbkdfHmacSha256Fixed(key, keyLen, fixed.data(), fixed.size(), out, outLen);
  secureZero(fixed.data(), fixed.size());  // Context 에 세션 식별 값이 들어올 수 있다
}

}  // namespace kcrypto
