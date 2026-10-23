// CTR(NIST SP 800-38A) · GCM(SP 800-38D, 논스 12바이트 · 태그 16바이트). kcrypto 내부와 kcrypto 시험만 쓴다.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include <kcrypto/detail/bytes.hpp>
#include <kcrypto/kcrypto.h>

namespace kcrypto {

// CPU 가 PCLMULQDQ(+SSSE3)를 지원하는지 런타임에 본다(x86-64 가 아니면 false).
bool ghashCpuHasPclmul();

// GHASH: 8비트 표(키마다 4 KiB) 방식, PCLMULQDQ 가 있으면 그것으로 가속한다.
class Ghash {
 public:
  Ghash() = default;
  Ghash(const Ghash&) = delete;
  Ghash& operator=(const Ghash&) = delete;
  ~Ghash() { clear(); }

  // allowAccel=false 면 표 방식만 쓴다(시험에서 두 경로를 비교하려고).
  void init(const uint8_t h[16], bool allowAccel = true);
  // y = (y ^ X_i)·H 를 16바이트 블록마다 반복한다. 마지막 블록이 모자라면 0 으로 채운다.
  void update(uint8_t y[16], const uint8_t* data, size_t n) const;
  bool accelerated() const { return accel_; }
  void clear();

 private:
  void mulTable(uint8_t y[16]) const;
  void updateClmul(uint8_t y[16], const uint8_t* data, size_t n) const;

  uint64_t mhi_[256] = {};
  uint64_t mlo_[256] = {};
  uint8_t h_[16] = {};
  bool accel_ = false;
};

// 4블록을 한꺼번에 암호화할 수 있는 블록 암호(블록끼리 엮어 명령 수준 병렬성을 얻는다).
template <class C>
concept HasEncrypt4 = requires(const C& c, const uint8_t* in, uint8_t* out) { c.encrypt4(in, out); };

namespace detail {
inline void incCounter(uint8_t ctr[16]) {
  for (int i = 15; i >= 0 && ++ctr[i] == 0; --i) {
  }
}
inline void xorBytes(const uint8_t* in, const uint8_t* ks, size_t m, uint8_t* out) {
  size_t i = 0;
  for (; i + 8 <= m; i += 8) {
    uint64_t a, k;
    std::memcpy(&a, in + i, 8);
    std::memcpy(&k, ks + i, 8);
    a ^= k;
    std::memcpy(out + i, &a, 8);
  }
  for (; i < m; ++i) out[i] = static_cast<uint8_t>(in[i] ^ ks[i]);
}
}  // namespace detail

// 128비트 빅 엔디언 카운터 블록으로 CTR 암복호. ctr 은 다음에 쓸 카운터로 바뀐다.
template <class Cipher>
void ctrXor(const Cipher& c, uint8_t ctr[16], const uint8_t* in, size_t n, uint8_t* out) {
  uint8_t ks[64];
  if constexpr (HasEncrypt4<Cipher>) {
    uint8_t ctrs[64];
    while (n >= 64) {
      for (int b = 0; b < 4; ++b) {
        std::memcpy(ctrs + 16 * b, ctr, 16);
        detail::incCounter(ctr);
      }
      c.encrypt4(ctrs, ks);
      detail::xorBytes(in, ks, 64, out);
      in += 64;
      out += 64;
      n -= 64;
    }
    kc_secure_zero(ctrs, sizeof(ctrs));
  }
  while (n > 0) {
    c.encryptBlock(ctr, ks);
    detail::incCounter(ctr);
    const size_t m = n < 16 ? n : 16;
    detail::xorBytes(in, ks, m, out);
    in += m;
    out += m;
    n -= m;
  }
  kc_secure_zero(ks, sizeof(ks));
}

template <class Cipher>
class Gcm {
 public:
  static constexpr size_t kNonceSize = 12;
  static constexpr size_t kTagSize = 16;
  // SP 800-38D: 평문은 2^39-256 비트 이하.
  static constexpr uint64_t kMaxBytes = (uint64_t{1} << 36) - 32;

  Gcm() = default;
  Gcm(const Gcm&) = delete;
  Gcm& operator=(const Gcm&) = delete;
  ~Gcm() { clear(); }

  bool setKey(const uint8_t* key, size_t keyLen, bool allowAccel = true) {
    if (!c_.setKey(key, keyLen)) return false;
    uint8_t h[16] = {};
    c_.encryptBlock(h, h);
    g_.init(h, allowAccel);
    kc_secure_zero(h, sizeof(h));
    return true;
  }

  void seal(const uint8_t nonce[12], const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out,
            uint8_t tag[16]) const {
    const size_t total = n;
    uint8_t ctr[16];
    initCounter(nonce, ctr);
    uint8_t y[16] = {};
    g_.update(y, aad, aadn);
    // 암호화한 조각을 캐시에 있을 때 바로 GHASH 한다.
    while (n > 0) {
      const size_t m = n < kChunk ? n : kChunk;
      ctrXor(c_, ctr, in, m, out);
      g_.update(y, out, m);
      in += m;
      out += m;
      n -= m;
    }
    finishLen(nonce, aadn, total, y, tag);
    kc_secure_zero(ctr, sizeof(ctr));
    kc_secure_zero(y, sizeof(y));
  }

  // 태그가 맞으면 true. 틀리면 out 을 0 으로 지우고 false — 복호문은 태그 확인 뒤에만 쓴다.
  bool open(const uint8_t nonce[12], const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out,
            const uint8_t tag[16]) const {
    uint8_t y[16] = {};
    g_.update(y, aad, aadn);
    g_.update(y, in, n);
    uint8_t expect[16];
    finishLen(nonce, aadn, n, y, expect);
    uint8_t diff = 0;
    for (int i = 0; i < 16; ++i) diff |= static_cast<uint8_t>(expect[i] ^ tag[i]);
    kc_secure_zero(expect, sizeof(expect));
    kc_secure_zero(y, sizeof(y));
    if (diff != 0) {
      if (n > 0) kc_secure_zero(out, n);
      return false;
    }
    uint8_t ctr[16];
    initCounter(nonce, ctr);
    ctrXor(c_, ctr, in, n, out);
    kc_secure_zero(ctr, sizeof(ctr));
    return true;
  }

  const Cipher& cipher() const { return c_; }
  const Ghash& ghash() const { return g_; }
  void clear() {
    c_.clear();
    g_.clear();
  }

 private:
  static constexpr size_t kChunk = 4096;

  static void initCounter(const uint8_t nonce[12], uint8_t ctr[16]) {
    std::memcpy(ctr, nonce, 12);
    ctr[12] = 0;
    ctr[13] = 0;
    ctr[14] = 0;
    ctr[15] = 2;  // J0 = nonce ‖ 1, 평문은 inc32(J0) 부터
  }

  void finishLen(const uint8_t nonce[12], size_t aadn, size_t n, uint8_t y[16], uint8_t tag[16]) const {
    uint8_t len[16];
    detail::storeBe64(len, static_cast<uint64_t>(aadn) * 8);
    detail::storeBe64(len + 8, static_cast<uint64_t>(n) * 8);
    g_.update(y, len, 16);
    uint8_t j0[16];
    std::memcpy(j0, nonce, 12);
    j0[12] = 0;
    j0[13] = 0;
    j0[14] = 0;
    j0[15] = 1;
    c_.encryptBlock(j0, j0);
    for (int i = 0; i < 16; ++i) tag[i] = static_cast<uint8_t>(y[i] ^ j0[i]);
    kc_secure_zero(j0, sizeof(j0));
  }

  Cipher c_;
  Ghash g_;
};

}  // namespace kcrypto
