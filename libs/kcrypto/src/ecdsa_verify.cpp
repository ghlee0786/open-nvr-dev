// ECDSA P-256 서명 검증(FIPS 186-4 6.4.2, 해시 SHA-256). 점 연산은 p256.cpp 의 linearCombinationX 를 그대로 쓰고,
// 여기에는 곡선 위수 n 위의 산술(s^-1 · u1 · u2)만 둔다 — p256.cpp 의 몽고메리 곱은 p ≡ -1 (mod 2^32) 에 맞춰
// u = t[0] 으로 줄여 놓아서 n 에는 쓸 수 없다. 입력(공개키 · 해시 · 서명)이 모두 공개 값이라 상수 시간은 따지지 않는다.
#include <kcrypto/detail/p256.hpp>

#include <kcrypto/detail/bytes.hpp>

namespace kcrypto::p256 {
namespace {

struct Sc {
  uint32_t w[8];  // 작은 자리부터
};

// n = ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551
constexpr Sc kN{{0xfc632551, 0xf3b9cac2, 0xa7179e84, 0xbce6faad, 0xffffffff, 0xffffffff, 0x00000000, 0xffffffff}};
constexpr Sc kNMinus2{{0xfc63254f, 0xf3b9cac2, 0xa7179e84, 0xbce6faad, 0xffffffff, 0xffffffff, 0x00000000, 0xffffffff}};

// -n^-1 mod 2^32(뉴턴 반복: n0·n0 ≡ 1 (mod 8) 에서 시작해 맞는 비트가 한 번에 두 배).
constexpr uint32_t computeN0Inv() {
  uint32_t x = kN.w[0];
  for (int i = 0; i < 5; ++i) x *= 2u - kN.w[0] * x;
  return 0u - x;
}
constexpr uint32_t kN0Inv = computeN0Inv();

// r = a - b(8워드), 빌림(0/1)을 돌려준다.
constexpr uint32_t subWords(Sc& r, const Sc& a, const Sc& b) {
  uint64_t borrow = 0;
  for (int i = 0; i < 8; ++i) {
    const uint64_t d = uint64_t{a.w[i]} - b.w[i] - borrow;
    r.w[i] = static_cast<uint32_t>(d);
    borrow = (d >> 32) & 1;
  }
  return static_cast<uint32_t>(borrow);
}

// carry:a ≥ n 이면 n 을 한 번 뺀다(a < 2n 일 때 결과 < n).
constexpr Sc reduceOnce(const Sc& a, uint32_t carry) {
  Sc t{};
  const uint32_t borrow = subWords(t, a, kN);
  return (carry != 0 || borrow == 0) ? t : a;
}

constexpr Sc add(const Sc& a, const Sc& b) {
  Sc s{};
  uint64_t carry = 0;
  for (int i = 0; i < 8; ++i) {
    carry += uint64_t{a.w[i]} + b.w[i];
    s.w[i] = static_cast<uint32_t>(carry);
    carry >>= 32;
  }
  return reduceOnce(s, static_cast<uint32_t>(carry));
}

// 몽고메리 곱 a·b·R^-1 mod n(CIOS, R = 2^256). b < n 이면 a 는 2^256 미만 아무 값이어도 결과 < n.
Sc mul(const Sc& a, const Sc& b) {
  uint32_t t[10] = {};
  for (int i = 0; i < 8; ++i) {
    uint64_t c = 0;
    for (int j = 0; j < 8; ++j) {
      c += uint64_t{a.w[j]} * b.w[i] + t[j];
      t[j] = static_cast<uint32_t>(c);
      c >>= 32;
    }
    c += t[8];
    t[8] = static_cast<uint32_t>(c);
    t[9] = static_cast<uint32_t>(c >> 32);
    const uint32_t u = t[0] * kN0Inv;
    c = (uint64_t{u} * kN.w[0] + t[0]) >> 32;
    for (int j = 1; j < 8; ++j) {
      c += uint64_t{u} * kN.w[j] + t[j];
      t[j - 1] = static_cast<uint32_t>(c);
      c >>= 32;
    }
    c += t[8];
    t[7] = static_cast<uint32_t>(c);
    t[8] = t[9] + static_cast<uint32_t>(c >> 32);
  }
  Sc r{};
  for (int i = 0; i < 8; ++i) r.w[i] = t[i];
  return reduceOnce(r, t[8]);
}

// R^2 mod n = 2^512 mod n — p256.cpp 의 kR2 와 같은 방식(1 을 512번 두 배).
constexpr Sc computeR2() {
  Sc x{};
  x.w[0] = 1;
  for (int i = 0; i < 512; ++i) x = add(x, x);
  return x;
}
constexpr Sc kR2 = computeR2();

// a^(n-2)·R = a^-1 의 몽고메리 표현(페르마). a 는 몽고메리 표현.
Sc invMont(const Sc& a) {
  Sc one{};
  one.w[0] = 1;
  Sc r = mul(one, kR2);
  for (int bit = 255; bit >= 0; --bit) {
    r = mul(r, r);
    if ((kNMinus2.w[bit / 32] >> (bit % 32)) & 1) r = mul(r, a);
  }
  return r;
}

Sc load(const uint8_t* p) {
  Sc r{};
  for (int i = 0; i < 8; ++i) r.w[i] = detail::loadBe32(p + 28 - 4 * i);
  return r;
}
void store(uint8_t* p, const Sc& a) {
  for (int i = 0; i < 8; ++i) detail::storeBe32(p + 28 - 4 * i, a.w[i]);
}

// 1 ≤ a ≤ n-1
bool inRange(const Sc& a) {
  uint32_t acc = 0;
  for (uint32_t v : a.w) acc |= v;
  Sc d{};
  return acc != 0 && subWords(d, a, kN) != 0;
}

bool equal(const Sc& a, const Sc& b) {
  uint32_t diff = 0;
  for (int i = 0; i < 8; ++i) diff |= a.w[i] ^ b.w[i];
  return diff == 0;
}

}  // namespace

bool ecdsaVerify(const uint8_t pub[65], const uint8_t hash[32], const uint8_t sig[64]) {
  if (!validPublicKey(pub)) return false;
  const Sc r = load(sig), s = load(sig + 32);
  if (!inRange(r) || !inRange(s)) return false;
  // e 는 해시 256비트 전부(n 과 비트 길이가 같다). e ≥ n 이어도 mul 이 줄여 준다.
  const Sc e = load(hash);
  const Sc w = invMont(mul(s, kR2));  // s^-1·R
  uint8_t u1[32], u2[32], x[32];
  store(u1, mul(e, w));  // e·w mod n
  store(u2, mul(r, w));  // r·w mod n
  if (!linearCombinationX(u1, u2, pub, x)) return false;
  // v = x mod n. x < p < 2n 이므로 한 번 빼면 된다.
  return equal(reduceOnce(load(x), 0), r);
}

}  // namespace kcrypto::p256
