#include <kcrypto/detail/gcm.hpp>

#include "tables.h"

#if defined(_M_X64) || defined(__x86_64__)
#define KC_X86_64 1
#include <immintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define KC_TARGET_CLMUL
#else
#include <cpuid.h>
// GCC · Clang 은 전체 빌드에 -mpclmul 을 켜지 않으므로 이 함수들만 대상 기능을 연다(런타임 감지 뒤에만 부른다).
#define KC_TARGET_CLMUL __attribute__((target("pclmul,ssse3")))
#endif
#endif

namespace kcrypto {

using detail::loadBe64;
using detail::storeBe64;

bool ghashCpuHasPclmul() {
#ifdef KC_X86_64
  static const bool has = [] {
#if defined(_MSC_VER) && !defined(__clang__)
    int r[4];
    __cpuid(r, 1);
    const unsigned ecx = static_cast<unsigned>(r[2]);
#else
    unsigned a, b, ecx, d;
    if (!__get_cpuid(1, &a, &b, &ecx, &d)) return false;
#endif
    return (ecx & (1u << 1)) != 0 && (ecx & (1u << 9)) != 0;  // PCLMULQDQ · SSSE3
  }();
  return has;
#else
  return false;
#endif
}

void Ghash::init(const uint8_t h[16], bool allowAccel) {
  clear();
  std::memcpy(h_, h, 16);
  accel_ = allowAccel && ghashCpuHasPclmul();

  // M[b] = b·H. GCM 비트 순서에서 바이트의 최상위 비트가 x^0 이므로 M[0x80] = H, M[0x40] = H·x, …
  uint64_t vh = loadBe64(h), vl = loadBe64(h + 8);
  mhi_[0x80] = vh;
  mlo_[0x80] = vl;
  for (int i = 0x40; i > 0; i >>= 1) {
    const uint64_t carry = vl & 1;
    vl = (vl >> 1) | (vh << 63);
    vh = (vh >> 1) ^ (carry ? 0xe100000000000000ull : 0);
    mhi_[i] = vh;
    mlo_[i] = vl;
  }
  for (int i = 2; i < 256; i <<= 1) {
    for (int j = 1; j < i; ++j) {
      mhi_[i + j] = mhi_[i] ^ mhi_[j];
      mlo_[i + j] = mlo_[i] ^ mlo_[j];
    }
  }
}

void Ghash::clear() {
  secureZero(mhi_, sizeof(mhi_));
  secureZero(mlo_, sizeof(mlo_));
  secureZero(h_, sizeof(h_));
  secureZero(&accel_, sizeof(accel_));
}

// y = y·H. Horner: Z = Z·x^8 ^ M[y_j] 를 마지막 바이트부터.
void Ghash::mulTable(uint8_t y[16]) const {
  const auto& red = tables::kGhashReduce;
  uint64_t zh = 0, zl = 0;
  for (int j = 15; j >= 0; --j) {
    const uint8_t rem = static_cast<uint8_t>(zl);
    zl = (zl >> 8) | (zh << 56);
    zh = (zh >> 8) ^ (uint64_t{red[rem]} << 48);
    zh ^= mhi_[y[j]];
    zl ^= mlo_[y[j]];
  }
  storeBe64(y, zh);
  storeBe64(y + 8, zl);
}

void Ghash::update(uint8_t y[16], const uint8_t* data, size_t n) const {
  if (n == 0) return;
  if (accel_) {
    updateClmul(y, data, n);
    return;
  }
  while (n >= 16) {
    for (int i = 0; i < 16; ++i) y[i] ^= data[i];
    mulTable(y);
    data += 16;
    n -= 16;
  }
  if (n > 0) {
    for (size_t i = 0; i < n; ++i) y[i] ^= data[i];
    mulTable(y);
  }
}

#ifdef KC_X86_64
namespace {

// 바이트를 뒤집은 값끼리 곱하고 GCM 다항식으로 줄인다(Intel "Carry-Less Multiplication and Its Usage
// for Computing the GCM Mode" 의 gfmul — 비트 반사는 1비트 왼쪽 이동으로 맞춘다).
KC_TARGET_CLMUL inline __m128i gfmul(__m128i a, __m128i b) {
  __m128i t3 = _mm_clmulepi64_si128(a, b, 0x00);
  __m128i t4 = _mm_clmulepi64_si128(a, b, 0x10);
  __m128i t5 = _mm_clmulepi64_si128(a, b, 0x01);
  __m128i t6 = _mm_clmulepi64_si128(a, b, 0x11);
  t4 = _mm_xor_si128(t4, t5);
  t5 = _mm_slli_si128(t4, 8);
  t4 = _mm_srli_si128(t4, 8);
  t3 = _mm_xor_si128(t3, t5);
  t6 = _mm_xor_si128(t6, t4);

  __m128i t7 = _mm_srli_epi32(t3, 31);
  __m128i t8 = _mm_srli_epi32(t6, 31);
  t3 = _mm_slli_epi32(t3, 1);
  t6 = _mm_slli_epi32(t6, 1);
  __m128i t9 = _mm_srli_si128(t7, 12);
  t8 = _mm_slli_si128(t8, 4);
  t7 = _mm_slli_si128(t7, 4);
  t3 = _mm_or_si128(t3, t7);
  t6 = _mm_or_si128(t6, t8);
  t6 = _mm_or_si128(t6, t9);

  t7 = _mm_slli_epi32(t3, 31);
  t8 = _mm_slli_epi32(t3, 30);
  t9 = _mm_slli_epi32(t3, 25);
  t7 = _mm_xor_si128(t7, t8);
  t7 = _mm_xor_si128(t7, t9);
  t8 = _mm_srli_si128(t7, 4);
  t7 = _mm_slli_si128(t7, 12);
  t3 = _mm_xor_si128(t3, t7);

  __m128i t2 = _mm_srli_epi32(t3, 1);
  t4 = _mm_srli_epi32(t3, 2);
  t5 = _mm_srli_epi32(t3, 7);
  t2 = _mm_xor_si128(t2, t4);
  t2 = _mm_xor_si128(t2, t5);
  t2 = _mm_xor_si128(t2, t8);
  t3 = _mm_xor_si128(t3, t2);
  return _mm_xor_si128(t6, t3);
}

}  // namespace

KC_TARGET_CLMUL void Ghash::updateClmul(uint8_t y[16], const uint8_t* data, size_t n) const {
  const __m128i bswap = _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
  const __m128i h = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(h_)), bswap);
  __m128i acc = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(y)), bswap);
  while (n >= 16) {
    const __m128i x = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(data)), bswap);
    acc = gfmul(_mm_xor_si128(acc, x), h);
    data += 16;
    n -= 16;
  }
  if (n > 0) {
    uint8_t last[16] = {};
    std::memcpy(last, data, n);
    const __m128i x = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(last)), bswap);
    acc = gfmul(_mm_xor_si128(acc, x), h);
    secureZero(last, sizeof(last));
  }
  _mm_storeu_si128(reinterpret_cast<__m128i*>(y), _mm_shuffle_epi8(acc, bswap));
}
#else
void Ghash::updateClmul(uint8_t*, const uint8_t*, size_t) const {}
#endif

}  // namespace kcrypto
