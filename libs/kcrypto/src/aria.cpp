#include <kcrypto/detail/aria.hpp>

#include <kcrypto/detail/bytes.hpp>
#include <kcrypto/kcrypto.h>

#include "tables.h"

namespace kcrypto {
namespace {

using detail::loadBe32;
using detail::rotr32;
using detail::storeBe32;
using tables::WordTable;

// 확산층 A 는 워드 연산으로 A = DW ∘ DB ∘ DW ∘ M 으로 나뉜다(M: 워드마다 "자기 바이트를 뺀 세 바이트 XOR").
// M 은 kAriaT1/T2 표에 미리 합쳐 두어 라운드마다 표 16번 읽기 + 워드 연산 몇 개로 끝난다.
inline void diffWord(uint32_t s[4]) {
  s[1] ^= s[2];
  s[2] ^= s[3];
  s[0] ^= s[1];
  s[3] ^= s[1];
  s[2] ^= s[0];
  s[1] ^= s[2];
}

inline uint32_t bswap32(uint32_t x) {
  return (x >> 24) | ((x >> 8) & 0x0000ff00u) | ((x << 8) & 0x00ff0000u) | (x << 24);
}

inline void diffByte(uint32_t s[4]) {
  s[1] = ((s[1] << 8) & 0xff00ff00u) ^ ((s[1] >> 8) & 0x00ff00ffu);
  s[2] = rotr32(s[2], 16);
  s[3] = bswap32(s[3]);
}

inline uint32_t subWord(const std::array<WordTable, 4>& t, uint32_t x) {
  return t[0][x >> 24] ^ t[1][(x >> 16) & 0xff] ^ t[2][(x >> 8) & 0xff] ^ t[3][x & 0xff];
}

// 키를 더한 상태에 치환층 + 확산층을 적용한다(FO 는 kAriaT1, FE 는 kAriaT2).
inline void substDiffuse(const std::array<WordTable, 4>& t, uint32_t s[4]) {
  for (int i = 0; i < 4; ++i) s[i] = subWord(t, s[i]);
  diffWord(s);
  diffByte(s);
  diffWord(s);
}

// 확산층 A 만(복호 라운드 키를 만들 때).
void diffuseOnly(uint32_t s[4]) {
  for (int i = 0; i < 4; ++i) {
    uint32_t y = s[i] ^ (s[i] >> 16);
    y ^= y >> 8;
    s[i] ^= (y & 0xff) * 0x01010101u;
  }
  diffWord(s);
  diffByte(s);
  diffWord(s);
}

void roundF(const std::array<WordTable, 4>& t, const uint32_t d[4], const uint32_t k[4], uint32_t out[4]) {
  for (int i = 0; i < 4; ++i) out[i] = d[i] ^ k[i];
  substDiffuse(t, out);
}

// 128비트 값(빅 엔디언 워드 4개)을 오른쪽으로 n 비트 회전한다.
void rotr128(const uint32_t in[4], unsigned n, uint32_t out[4]) {
  const unsigned q = n / 32, r = n % 32;
  for (unsigned i = 0; i < 4; ++i) {
    const uint32_t a = in[(i + 4 - q) % 4];
    const uint32_t b = in[(i + 3 - q) % 4];
    out[i] = r ? (a >> r) | (b << (32 - r)) : a;
  }
}

// B 개의 독립 블록을 같은 라운드 키로 함께 처리한다(B>1 이면 블록끼리 엮여 표 읽기 지연이 겹친다).
template <int B>
void cryptBlocks(const uint32_t (*rk)[4], int rounds, const uint8_t* in, uint8_t* out) {
  uint32_t s[B][4];
  for (int b = 0; b < B; ++b)
    for (int i = 0; i < 4; ++i) s[b][i] = loadBe32(in + 16 * b + 4 * i) ^ rk[0][i];
  // 라운드 1..n-1 은 FO · FE 가 번갈아 오고 n-1 은 홀수(FO)다 — 둘씩 묶어 표 선택 분기를 없앤다.
  int r = 1;
  for (; r + 1 < rounds; r += 2) {
    for (int b = 0; b < B; ++b) {
      substDiffuse(tables::kAriaT1, s[b]);
      for (int i = 0; i < 4; ++i) s[b][i] ^= rk[r][i];
    }
    for (int b = 0; b < B; ++b) {
      substDiffuse(tables::kAriaT2, s[b]);
      for (int i = 0; i < 4; ++i) s[b][i] ^= rk[r + 1][i];
    }
  }
  for (int b = 0; b < B; ++b) {
    substDiffuse(tables::kAriaT1, s[b]);
    for (int i = 0; i < 4; ++i) s[b][i] ^= rk[r][i];
  }
  // 마지막 라운드: SL2(SB3 SB4 SB1 SB2) 뒤 키 XOR, 확산층 없음.
  const auto& sb = tables::kAriaSb;
  for (int b = 0; b < B; ++b) {
    for (int i = 0; i < 4; ++i) {
      const uint32_t x = s[b][i];
      const uint32_t y = (uint32_t{sb[2][x >> 24]} << 24) | (uint32_t{sb[3][(x >> 16) & 0xff]} << 16) |
                         (uint32_t{sb[0][(x >> 8) & 0xff]} << 8) | uint32_t{sb[1][x & 0xff]};
      storeBe32(out + 16 * b + 4 * i, y ^ rk[rounds][i]);
    }
  }
  // 중간값 지우기 — 블록마다 부르므로 함수 호출 대신 volatile 워드 쓰기.
  volatile uint32_t* vs = &s[0][0];
  for (int i = 0; i < 4 * B; ++i) vs[i] = 0;
}

}  // namespace

bool Aria::setKey(const uint8_t* key, size_t keyLen) {
  if (key == nullptr || (keyLen != 16 && keyLen != 24 && keyLen != 32)) return false;
  clear();
  rounds_ = keyLen == 16 ? 12 : keyLen == 24 ? 14 : 16;

  uint32_t w[4][4] = {};
  uint32_t kr[4] = {};
  uint32_t tmp[4];
  for (int i = 0; i < 4; ++i) w[0][i] = loadBe32(key + 4 * i);
  for (size_t i = 0; i < (keyLen - 16) / 4; ++i) kr[i] = loadBe32(key + 16 + 4 * i);

  // 키 길이에 따라 CK1..CK3 = (C1,C2,C3) · (C2,C3,C1) · (C3,C1,C2).
  const size_t ci = (keyLen - 16) / 8;
  const auto& ck1 = tables::kAriaC[ci];
  const auto& ck2 = tables::kAriaC[(ci + 1) % 3];
  const auto& ck3 = tables::kAriaC[(ci + 2) % 3];
  roundF(tables::kAriaT1, w[0], ck1.data(), w[1]);
  for (int i = 0; i < 4; ++i) w[1][i] ^= kr[i];
  roundF(tables::kAriaT2, w[1], ck2.data(), w[2]);
  for (int i = 0; i < 4; ++i) w[2][i] ^= w[0][i];
  roundF(tables::kAriaT1, w[2], ck3.data(), w[3]);
  for (int i = 0; i < 4; ++i) w[3][i] ^= w[1][i];

  // ek(4g+j+1) = W[j] ^ (W[j+1] 을 오른쪽 회전) — 회전량은 19 · 31 · 왼쪽 61 · 왼쪽 31 · 왼쪽 19.
  static constexpr unsigned kRot[5] = {19, 31, 128 - 61, 128 - 31, 128 - 19};
  for (int i = 0; i <= rounds_; ++i) {
    const int g = i / 4, j = i % 4;
    rotr128(w[(j + 1) % 4], kRot[g], tmp);
    for (int k = 0; k < 4; ++k) ek_[i][k] = w[j][k] ^ tmp[k];
  }

  // 복호 키: dk1 = ek(n+1), dk(i) = A(ek(n+2-i)), dk(n+1) = ek1.
  for (int k = 0; k < 4; ++k) {
    dk_[0][k] = ek_[rounds_][k];
    dk_[rounds_][k] = ek_[0][k];
  }
  for (int i = 1; i < rounds_; ++i) {
    for (int k = 0; k < 4; ++k) dk_[i][k] = ek_[rounds_ - i][k];
    diffuseOnly(dk_[i]);
  }

  kc_secure_zero(w, sizeof(w));
  kc_secure_zero(kr, sizeof(kr));
  kc_secure_zero(tmp, sizeof(tmp));
  return true;
}

void Aria::encryptBlock(const uint8_t in[16], uint8_t out[16]) const { cryptBlocks<1>(ek_, rounds_, in, out); }

void Aria::decryptBlock(const uint8_t in[16], uint8_t out[16]) const { cryptBlocks<1>(dk_, rounds_, in, out); }

void Aria::encrypt4(const uint8_t in[64], uint8_t out[64]) const {
  cryptBlocks<2>(ek_, rounds_, in, out);
  cryptBlocks<2>(ek_, rounds_, in + 32, out + 32);
}

void Aria::clear() {
  kc_secure_zero(ek_, sizeof(ek_));
  kc_secure_zero(dk_, sizeof(dk_));
  rounds_ = 0;
}

}  // namespace kcrypto
