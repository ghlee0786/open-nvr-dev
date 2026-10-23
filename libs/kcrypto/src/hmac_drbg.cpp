#include <kcrypto/detail/hmac_drbg.hpp>

#include <cstring>

#include <kcrypto/detail/bytes.hpp>
#include <kcrypto/detail/hmac.hpp>

namespace kcrypto {

// HMAC_DRBG_Update: provided_data = a ‖ b ‖ c (비어 있으면 두 번째 단계를 건너뛴다).
void HmacDrbg::update(const uint8_t* a, size_t an, const uint8_t* b, size_t bn, const uint8_t* c, size_t cn) {
  const bool provided = an + bn + cn > 0;
  for (uint8_t round = 0; round < (provided ? 2 : 1); ++round) {
    Hmac h(k_, sizeof(k_));
    h.update(v_, sizeof(v_));
    h.update(&round, 1);
    h.update(a, an);
    h.update(b, bn);
    h.update(c, cn);
    h.final(k_);
    Hmac::compute(k_, sizeof(k_), v_, sizeof(v_), v_);
  }
}

void HmacDrbg::instantiate(const uint8_t* entropy, size_t entropyLen, const uint8_t* nonce, size_t nonceLen,
                           const uint8_t* pers, size_t persLen) {
  std::memset(k_, 0x00, sizeof(k_));
  std::memset(v_, 0x01, sizeof(v_));
  update(entropy, entropyLen, nonce, nonceLen, pers, persLen);
  counter_ = 1;
}

void HmacDrbg::reseed(const uint8_t* entropy, size_t entropyLen, const uint8_t* addl, size_t addlLen) {
  update(entropy, entropyLen, addl, addlLen, nullptr, 0);
  counter_ = 1;
}

bool HmacDrbg::generate(uint8_t* out, size_t n, const uint8_t* addl, size_t addlLen) {
  if (counter_ == 0 || counter_ > kReseedInterval || n > kMaxRequest) return false;
  if (addlLen > 0) update(addl, addlLen, nullptr, 0, nullptr, 0);
  Hmac h(k_, sizeof(k_));
  while (n > 0) {
    h.update(v_, sizeof(v_));
    h.final(v_);
    const size_t m = n < sizeof(v_) ? n : sizeof(v_);
    std::memcpy(out, v_, m);
    out += m;
    n -= m;
  }
  update(addl, addlLen, nullptr, 0, nullptr, 0);
  ++counter_;
  return true;
}

void HmacDrbg::clear() {
  secureZero(k_, sizeof(k_));
  secureZero(v_, sizeof(v_));
  secureZero(&counter_, sizeof(counter_));
}

}  // namespace kcrypto
