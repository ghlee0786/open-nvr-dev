#include <kcrypto/detail/hmac.hpp>

#include <cstring>

#include <kcrypto/detail/bytes.hpp>
#include <kcrypto/kcrypto.h>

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
  kc_secure_zero(k, sizeof(k));
  kc_secure_zero(pad, sizeof(pad));
}

void Hmac::update(const uint8_t* m, size_t n) { cur_.update(m, n); }

void Hmac::final(uint8_t out[32]) {
  uint8_t ih[32];
  cur_.final(ih);
  Sha256 o = outer0_;
  o.update(ih, 32);
  o.final(out);
  kc_secure_zero(ih, sizeof(ih));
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
  kc_secure_zero(u, sizeof(u));
  kc_secure_zero(t, sizeof(t));
}

}  // namespace kcrypto
