#include <kcrypto/detail/lea.hpp>

#include <kcrypto/detail/bytes.hpp>
#include <kcrypto/kcrypto.h>

#include "tables.h"

#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#endif

namespace kcrypto {

using detail::loadLe32;
using detail::rotl32;
using detail::rotr32;
using detail::storeLe32;

bool Lea::setKey(const uint8_t* key, size_t keyLen) {
  if (key == nullptr || (keyLen != 16 && keyLen != 24 && keyLen != 32)) return false;
  clear();
  const unsigned nk = static_cast<unsigned>(keyLen / 4);  // 키 워드 수 4 · 6 · 8
  rounds_ = keyLen == 16 ? 24 : keyLen == 24 ? 28 : 32;
  static constexpr unsigned kShift[6] = {1, 3, 6, 11, 13, 17};

  uint32_t t[8] = {};
  for (unsigned i = 0; i < nk; ++i) t[i] = loadLe32(key + 4 * i);
  const auto& delta = tables::kLeaDelta;
  for (unsigned i = 0; i < static_cast<unsigned>(rounds_); ++i) {
    if (nk == 4) {
      const uint32_t d = delta[i % 4];
      for (unsigned j = 0; j < 4; ++j) t[j] = rotl32(t[j] + rotl32(d, i + j), kShift[j]);
      rk_[i][0] = t[0];
      rk_[i][1] = t[1];
      rk_[i][2] = t[2];
      rk_[i][3] = t[1];
      rk_[i][4] = t[3];
      rk_[i][5] = t[1];
    } else if (nk == 6) {
      const uint32_t d = delta[i % 6];
      for (unsigned j = 0; j < 6; ++j) {
        t[j] = rotl32(t[j] + rotl32(d, i + j), kShift[j]);
        rk_[i][j] = t[j];
      }
    } else {
      const uint32_t d = delta[i % 8];
      for (unsigned j = 0; j < 6; ++j) {
        const unsigned idx = (6 * i + j) % 8;
        t[idx] = rotl32(t[idx] + rotl32(d, i + j), kShift[j]);
        rk_[i][j] = t[idx];
      }
    }
  }
  kc_secure_zero(t, sizeof(t));
  return true;
}

void Lea::encryptBlock(const uint8_t in[16], uint8_t out[16]) const {
  uint32_t x0 = loadLe32(in), x1 = loadLe32(in + 4), x2 = loadLe32(in + 8), x3 = loadLe32(in + 12);
  for (int i = 0; i < rounds_; ++i) {
    const uint32_t* k = rk_[i];
    const uint32_t n3 = x0;
    x0 = rotl32((x0 ^ k[0]) + (x1 ^ k[1]), 9);
    x1 = rotr32((x1 ^ k[2]) + (x2 ^ k[3]), 5);
    x2 = rotr32((x2 ^ k[4]) + (x3 ^ k[5]), 3);
    x3 = n3;
  }
  storeLe32(out, x0);
  storeLe32(out + 4, x1);
  storeLe32(out + 8, x2);
  storeLe32(out + 12, x3);
}

#if defined(_M_X64) || defined(__x86_64__)
namespace {

template <int N>
inline __m128i rotl4(__m128i x) {
  return _mm_or_si128(_mm_slli_epi32(x, N), _mm_srli_epi32(x, 32 - N));
}

// 32비트 워드 4×4 전치(자기 역연산): 블록 b 의 워드 j ↔ 레지스터 j 의 칸 b.
inline void transpose(__m128i& a, __m128i& b, __m128i& c, __m128i& d) {
  const __m128i t0 = _mm_unpacklo_epi32(a, b), t1 = _mm_unpacklo_epi32(c, d);
  const __m128i t2 = _mm_unpackhi_epi32(a, b), t3 = _mm_unpackhi_epi32(c, d);
  a = _mm_unpacklo_epi64(t0, t1);
  b = _mm_unpackhi_epi64(t0, t1);
  c = _mm_unpacklo_epi64(t2, t3);
  d = _mm_unpackhi_epi64(t2, t3);
}

}  // namespace

// LEA 는 32비트 ARX 라 블록 4개를 워드별로 모으면 SSE2(x86-64 기본 명령)로 한 번에 돈다.
void Lea::encrypt4(const uint8_t in[64], uint8_t out[64]) const {
  __m128i x0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in));
  __m128i x1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + 16));
  __m128i x2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + 32));
  __m128i x3 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + 48));
  transpose(x0, x1, x2, x3);
  for (int i = 0; i < rounds_; ++i) {
    const uint32_t* k = rk_[i];
    const __m128i n3 = x0;
    auto key = [&](int j) { return _mm_set1_epi32(static_cast<int>(k[j])); };
    x0 = rotl4<9>(_mm_add_epi32(_mm_xor_si128(x0, key(0)), _mm_xor_si128(x1, key(1))));
    x1 = rotl4<27>(_mm_add_epi32(_mm_xor_si128(x1, key(2)), _mm_xor_si128(x2, key(3))));
    x2 = rotl4<29>(_mm_add_epi32(_mm_xor_si128(x2, key(4)), _mm_xor_si128(x3, key(5))));
    x3 = n3;
  }
  transpose(x0, x1, x2, x3);
  _mm_storeu_si128(reinterpret_cast<__m128i*>(out), x0);
  _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 16), x1);
  _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 32), x2);
  _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 48), x3);
}
#else
void Lea::encrypt4(const uint8_t in[64], uint8_t out[64]) const {
  for (int b = 0; b < 4; ++b) encryptBlock(in + 16 * b, out + 16 * b);
}
#endif

void Lea::decryptBlock(const uint8_t in[16], uint8_t out[16]) const {
  uint32_t x0 = loadLe32(in), x1 = loadLe32(in + 4), x2 = loadLe32(in + 8), x3 = loadLe32(in + 12);
  for (int i = rounds_ - 1; i >= 0; --i) {
    const uint32_t* k = rk_[i];
    const uint32_t p0 = x3;
    const uint32_t p1 = (rotr32(x0, 9) - (p0 ^ k[0])) ^ k[1];
    const uint32_t p2 = (rotl32(x1, 5) - (p1 ^ k[2])) ^ k[3];
    const uint32_t p3 = (rotl32(x2, 3) - (p2 ^ k[4])) ^ k[5];
    x0 = p0;
    x1 = p1;
    x2 = p2;
    x3 = p3;
  }
  storeLe32(out, x0);
  storeLe32(out + 4, x1);
  storeLe32(out + 8, x2);
  storeLe32(out + 12, x3);
}

void Lea::clear() {
  kc_secure_zero(rk_, sizeof(rk_));
  rounds_ = 0;
}

}  // namespace kcrypto
