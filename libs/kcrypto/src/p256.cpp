// P-256 ECDH. 체 원소는 32비트 8개(작은 자리부터)의 몽고메리 표현(R = 2^256)이고,
// 점 연산은 Renes–Costello–Batina 2016 의 완전 덧셈 공식(Algorithm 4, a = -3, 사영 좌표)을 쓴다.
// 완전 공식이라 두 배 · 무한원점 · 같은 점 덧셈에 분기가 없고, 스칼라 곱은 4비트 고정 창 + 표 전체를 훑는
// 마스크 선택이라 비밀 스칼라에 따라 갈라지는 분기 · 메모리 주소가 없다.
#include <kcrypto/detail/p256.hpp>

#include <cstring>

#include <kcrypto/detail/bytes.hpp>

namespace kcrypto::p256 {
namespace {

struct Fe {
  uint32_t w[8];
};

constexpr Fe feFromHex(const char* s) {  // 빅 엔디언 16진수 64자
  Fe r{};
  for (int i = 0; i < 64; ++i) {
    const char c = s[i];
    const uint32_t v = c <= '9' ? static_cast<uint32_t>(c - '0') : static_cast<uint32_t>((c | 0x20) - 'a' + 10);
    const int bit = (63 - i) * 4;
    r.w[bit / 32] |= v << (bit % 32);
  }
  return r;
}

constexpr Fe kP = feFromHex("ffffffff00000001000000000000000000000000ffffffffffffffffffffffff");
constexpr Fe kN = feFromHex("ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551");
constexpr Fe kB = feFromHex("5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b");
constexpr Fe kGx = feFromHex("6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296");
constexpr Fe kGy = feFromHex("4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5");
constexpr Fe kPMinus2 = feFromHex("ffffffff00000001000000000000000000000000fffffffffffffffffffffffd");

// r = a - b(8워드), 빌림(0/1)을 돌려준다.
constexpr uint32_t subWords(Fe& r, const Fe& a, const Fe& b) {
  uint64_t borrow = 0;
  for (int i = 0; i < 8; ++i) {
    const uint64_t d = uint64_t{a.w[i]} - b.w[i] - borrow;
    r.w[i] = static_cast<uint32_t>(d);
    borrow = (d >> 32) & 1;
  }
  return static_cast<uint32_t>(borrow);
}

// mask 가 모두 1 이면 r = a.
constexpr void cmov(Fe& r, const Fe& a, uint32_t mask) {
  for (int i = 0; i < 8; ++i) r.w[i] = (r.w[i] & ~mask) | (a.w[i] & mask);
}

constexpr Fe add(const Fe& a, const Fe& b) {
  Fe s{}, t{};
  uint64_t carry = 0;
  for (int i = 0; i < 8; ++i) {
    carry += uint64_t{a.w[i]} + b.w[i];
    s.w[i] = static_cast<uint32_t>(carry);
    carry >>= 32;
  }
  const uint32_t borrow = subWords(t, s, kP);
  // a + b ≥ p(올림이 났거나 빼기에서 빌림이 없음)이면 t = a + b - p
  cmov(s, t, 0u - (static_cast<uint32_t>(carry) | (borrow ^ 1u)));
  return s;
}

Fe sub(const Fe& a, const Fe& b) {
  Fe d{};
  const uint32_t mask = 0u - subWords(d, a, b);
  uint64_t carry = 0;
  for (int i = 0; i < 8; ++i) {
    carry += uint64_t{d.w[i]} + (kP.w[i] & mask);
    d.w[i] = static_cast<uint32_t>(carry);
    carry >>= 32;
  }
  return d;
}

// 몽고메리 곱 a·b·R^-1 mod p(CIOS). p ≡ -1 (mod 2^32) 이라 -p^-1 mod 2^32 = 1 → u = t[0].
Fe mul(const Fe& a, const Fe& b) {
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
    const uint32_t u = t[0];
    c = (uint64_t{u} * kP.w[0] + t[0]) >> 32;
    for (int j = 1; j < 8; ++j) {
      c += uint64_t{u} * kP.w[j] + t[j];
      t[j - 1] = static_cast<uint32_t>(c);
      c >>= 32;
    }
    c += t[8];
    t[7] = static_cast<uint32_t>(c);
    t[8] = t[9] + static_cast<uint32_t>(c >> 32);
  }
  Fe r{}, s{};
  std::memcpy(r.w, t, sizeof(r.w));
  const uint32_t borrow = subWords(s, r, kP);
  cmov(r, s, 0u - (t[8] | (borrow ^ 1u)));  // t < 2p 이므로 한 번 빼면 된다
  secureZero(t, sizeof(t));
  return r;
}

// R^2 mod p = 2^512 mod p — 1 을 512번 두 배 해서 만든다(손으로 옮긴 상수를 두지 않으려고).
constexpr Fe computeR2() {
  Fe x{};
  x.w[0] = 1;
  for (int i = 0; i < 512; ++i) x = add(x, x);
  return x;
}
constexpr Fe kR2 = computeR2();

Fe toMont(const Fe& a) { return mul(a, kR2); }
Fe fromMont(const Fe& a) {
  Fe one{};
  one.w[0] = 1;
  return mul(a, one);
}
Fe montOne() {
  Fe one{};
  one.w[0] = 1;
  return toMont(one);
}

// a^(p-2) = a^-1(페르마). 지수는 공개 상수라 비트에 따른 분기가 비밀을 드러내지 않는다.
Fe inv(const Fe& a) {
  Fe r = montOne();
  for (int bit = 255; bit >= 0; --bit) {
    r = mul(r, r);
    if ((kPMinus2.w[bit / 32] >> (bit % 32)) & 1) r = mul(r, a);
  }
  return r;
}

uint32_t isZero(const Fe& a) {
  uint32_t acc = 0;
  for (uint32_t v : a.w) acc |= v;
  return static_cast<uint32_t>((uint64_t{acc} - 1) >> 63);  // acc == 0 이면 1
}

bool equal(const Fe& a, const Fe& b) {
  Fe d{};
  subWords(d, a, b);
  return isZero(d) != 0;
}

Fe load(const uint8_t* p) {
  Fe r{};
  for (int i = 0; i < 8; ++i) r.w[i] = detail::loadBe32(p + 28 - 4 * i);
  return r;
}
void store(uint8_t* p, const Fe& a) {
  for (int i = 0; i < 8; ++i) detail::storeBe32(p + 28 - 4 * i, a.w[i]);
}
bool lessThan(const Fe& a, const Fe& m) {
  Fe d{};
  return subWords(d, a, m) != 0;
}

struct Point {
  Fe x, y, z;  // 사영 좌표(몽고메리 표현). 무한원점은 (0 : 1 : 0).
};

struct Curve {
  Fe b, gx, gy, one;
};
const Curve& curve() {
  static const Curve c{toMont(kB), toMont(kGx), toMont(kGy), montOne()};
  return c;
}

// RCB 2016 Algorithm 4(완전 덧셈, a = -3). P = Q · 무한원점도 같은 식으로 처리한다.
Point addPoints(const Point& p, const Point& q) {
  const Fe& b = curve().b;
  Fe t0 = mul(p.x, q.x), t1 = mul(p.y, q.y), t2 = mul(p.z, q.z);
  Fe t3 = add(p.x, p.y), t4 = add(q.x, q.y);
  t3 = mul(t3, t4);
  t4 = add(t0, t1);
  t3 = sub(t3, t4);
  t4 = add(p.y, p.z);
  Fe x3 = add(q.y, q.z);
  t4 = mul(t4, x3);
  x3 = add(t1, t2);
  t4 = sub(t4, x3);
  x3 = add(p.x, p.z);
  Fe y3 = add(q.x, q.z);
  x3 = mul(x3, y3);
  y3 = add(t0, t2);
  y3 = sub(x3, y3);
  Fe z3 = mul(b, t2);
  x3 = sub(y3, z3);
  z3 = add(x3, x3);
  x3 = add(x3, z3);
  z3 = sub(t1, x3);
  x3 = add(t1, x3);
  y3 = mul(b, y3);
  t1 = add(t2, t2);
  t2 = add(t1, t2);
  y3 = sub(y3, t2);
  y3 = sub(y3, t0);
  t1 = add(y3, y3);
  y3 = add(t1, y3);
  t1 = add(t0, t0);
  t0 = add(t1, t0);
  t0 = sub(t0, t2);
  t1 = mul(t4, y3);
  t2 = mul(t0, y3);
  y3 = mul(x3, z3);
  y3 = add(y3, t2);
  x3 = mul(t3, x3);
  x3 = sub(x3, t1);
  z3 = mul(z3, t4);
  t1 = mul(t3, t0);
  z3 = add(z3, t1);
  return {x3, y3, z3};
}

// k·P, k 는 빅 엔디언 32바이트. 4비트 고정 창, 표 선택은 16칸을 모두 훑는 마스크로.
Point scalarMul(const uint8_t k[32], const Point& p) {
  Point table[16];
  table[0] = {Fe{}, curve().one, Fe{}};
  table[1] = p;
  for (int i = 2; i < 16; ++i) table[i] = addPoints(table[i - 1], p);
  Point r = table[0], sel{};
  for (int i = 0; i < 64; ++i) {
    for (int d = 0; d < 4; ++d) r = addPoints(r, r);
    const uint32_t nib = (i & 1) ? (k[i / 2] & 15u) : (k[i / 2] >> 4);
    sel = table[0];
    for (uint32_t j = 1; j < 16; ++j) {
      const uint32_t mask = 0u - static_cast<uint32_t>((uint64_t{j ^ nib} - 1) >> 63);
      cmov(sel.x, table[j].x, mask);
      cmov(sel.y, table[j].y, mask);
      cmov(sel.z, table[j].z, mask);
    }
    r = addPoints(r, sel);
  }
  secureZero(table, sizeof(table));
  secureZero(&sel, sizeof(sel));
  return r;
}

// 사영 → 아핀(일반 표현). 무한원점이면 false.
bool toAffine(const Point& p, Fe& x, Fe& y) {
  if (isZero(p.z)) return false;
  const Fe zi = inv(p.z);
  x = fromMont(mul(p.x, zi));
  y = fromMont(mul(p.y, zi));
  return true;
}

// 몽고메리 표현 (x, y) 가 y^2 = x^3 - 3x + b 를 만족하는지.
bool onCurve(const Fe& x, const Fe& y) {
  const Fe x3 = mul(mul(x, x), x);
  const Fe threeX = add(add(x, x), x);
  const Fe rhs = add(sub(x3, threeX), curve().b);
  return equal(mul(y, y), rhs);
}

}  // namespace

bool validPrivateKey(const uint8_t d[32]) {
  const Fe k = load(d);
  return !isZero(k) && lessThan(k, kN);
}

bool validPublicKey(const uint8_t pub[65]) {
  if (pub[0] != 0x04) return false;
  const Fe x = load(pub + 1), y = load(pub + 33);
  if (!lessThan(x, kP) || !lessThan(y, kP)) return false;
  return onCurve(toMont(x), toMont(y));
}

bool publicKey(const uint8_t d[32], uint8_t pub[65]) {
  std::memset(pub, 0, 65);
  if (!validPrivateKey(d)) return false;
  const Curve& c = curve();
  const Point q = scalarMul(d, {c.gx, c.gy, c.one});
  Fe x{}, y{};
  if (!toAffine(q, x, y)) return false;
  pub[0] = 0x04;
  store(pub + 1, x);
  store(pub + 33, y);
  return true;
}

bool sharedSecret(const uint8_t d[32], const uint8_t peer[65], uint8_t z[32]) {
  std::memset(z, 0, 32);
  if (!validPrivateKey(d) || !validPublicKey(peer)) return false;
  const Point q{toMont(load(peer + 1)), toMont(load(peer + 33)), curve().one};
  Point s = scalarMul(d, q);
  Fe x{}, y{};
  const bool ok = toAffine(s, x, y);
  if (ok) store(z, x);
  secureZero(&s, sizeof(s));
  secureZero(&x, sizeof(x));
  secureZero(&y, sizeof(y));
  return ok;
}

// 검증의 입력은 모두 공개 값이라 상수 시간일 필요는 없지만, 따로 빠른 경로(샤미르 기법 등)를 두지 않고
// 위의 스칼라 곱을 그대로 두 번 쓴다 — 검증된 코드 경로 하나만 유지하려고.
bool linearCombinationX(const uint8_t u1[32], const uint8_t u2[32], const uint8_t pub[65], uint8_t x[32]) {
  std::memset(x, 0, 32);
  const Curve& c = curve();
  const Point q{toMont(load(pub + 1)), toMont(load(pub + 33)), c.one};
  const Point sum = addPoints(scalarMul(u1, {c.gx, c.gy, c.one}), scalarMul(u2, q));
  Fe ax{}, ay{};
  if (!toAffine(sum, ax, ay)) return false;
  store(x, ax);
  return true;
}

}  // namespace kcrypto::p256
