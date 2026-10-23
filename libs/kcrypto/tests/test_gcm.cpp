#include <gtest/gtest.h>

#include <cstring>
#include <new>
#include <random>
#include <set>

#include <kcrypto/aead_context.hpp>
#include <kcrypto/detail/aria.hpp>
#include <kcrypto/detail/gcm.hpp>
#include <kcrypto/detail/lea.hpp>
#include <kcrypto/kcrypto.h>

#include "test_util.hpp"

using kctest::hex;
using kctest::toHex;

namespace {

template <class Cipher, size_t N>
void checkGcm(const kctest::GcmVec (&vecs)[N], bool allowAccel) {
  for (const auto& v : vecs) {
    const auto k = hex(v.key), iv = hex(v.iv), a = hex(v.aad), p = hex(v.pt), c = hex(v.ct), t = hex(v.tag);
    kcrypto::Gcm<Cipher> gcm;
    ASSERT_TRUE(gcm.setKey(k.data(), k.size(), allowAccel));
    std::vector<uint8_t> out(p.size()), back(p.size());
    uint8_t tag[16];
    gcm.seal(iv.data(), a.data(), a.size(), p.data(), p.size(), out.data(), tag);
    EXPECT_EQ(toHex(out), v.ct) << "키 " << v.key;
    EXPECT_EQ(toHex(tag, 16), v.tag) << "키 " << v.key;
    EXPECT_TRUE(gcm.open(iv.data(), a.data(), a.size(), c.data(), c.size(), back.data(), t.data()));
    EXPECT_EQ(toHex(back), v.pt);
  }
}

kc_suite suiteFor(bool aria, size_t keyLen) {
  if (aria) return keyLen == 32 ? KC_SUITE_ARIA256_GCM : KC_SUITE_ARIA128_GCM;
  return keyLen == 32 ? KC_SUITE_LEA256_GCM : KC_SUITE_LEA128_GCM;
}

// C API 로 KAT · 태그 1비트 변조 · 제자리 처리를 본다(16/32바이트 키 벡터만 — suite 가 192 를 두지 않는다).
template <size_t N>
void checkApi(const kctest::GcmVec (&vecs)[N], bool aria, std::set<int>& suites) {
  for (const auto& v : vecs) {
    const auto k = hex(v.key), iv = hex(v.iv), a = hex(v.aad), p = hex(v.pt), c = hex(v.ct), t = hex(v.tag);
    if (k.size() == 24) continue;
    const kc_suite s = suiteFor(aria, k.size());
    suites.insert(s);
    std::vector<uint8_t> out(p.size()), back(p.size());
    uint8_t tag[16];
    ASSERT_EQ(kc_aead_encrypt(s, k.data(), iv.data(), a.data(), a.size(), p.data(), p.size(), out.data(), tag), KC_OK);
    EXPECT_EQ(toHex(out), v.ct);
    EXPECT_EQ(toHex(tag, 16), v.tag);
    ASSERT_EQ(kc_aead_decrypt(s, k.data(), iv.data(), a.data(), a.size(), c.data(), c.size(), back.data(), t.data()),
              KC_OK);
    EXPECT_EQ(toHex(back), v.pt);

    // 태그 1비트 변조 → KC_ERR_AUTH, out 은 0 으로 지워진다.
    auto bad = t;
    bad[7] ^= 0x10;
    std::vector<uint8_t> junk(p.size(), 0xa5);
    EXPECT_EQ(kc_aead_decrypt(s, k.data(), iv.data(), a.data(), a.size(), c.data(), c.size(), junk.data(), bad.data()),
              KC_ERR_AUTH);
    EXPECT_EQ(junk, std::vector<uint8_t>(p.size(), 0));

    // 제자리(in == out) 암복호.
    auto buf = p;
    ASSERT_EQ(kc_aead_encrypt(s, k.data(), iv.data(), a.data(), a.size(), buf.data(), buf.size(), buf.data(), tag),
              KC_OK);
    EXPECT_EQ(toHex(buf), v.ct);
    ASSERT_EQ(kc_aead_decrypt(s, k.data(), iv.data(), a.data(), a.size(), buf.data(), buf.size(), buf.data(), tag),
              KC_OK);
    EXPECT_EQ(toHex(buf), v.pt);
  }
}

}  // namespace

// ARIA-128/256-GCM: RFC 8269 부록 A.2(SRTP_AEAD_ARIA_128_GCM · SRTP_AEAD_ARIA_256_GCM)
TEST(Gcm, AriaRfc8269Vectors) {
  checkGcm<kcrypto::Aria>(kctest::kAriaGcmRfc8269, true);
  checkGcm<kcrypto::Aria>(kctest::kAriaGcmRfc8269, false);
}

// LEA-128/192/256-GCM: KCMVP 검증기준 V3.0 벡터
TEST(Gcm, LeaKcmvpVectors) {
  checkGcm<kcrypto::Lea>(kctest::kLeaGcmKcmvp, true);
  checkGcm<kcrypto::Lea>(kctest::kLeaGcmKcmvp, false);
}

// 8비트 표 GHASH 와 PCLMULQDQ GHASH 가 임의 입력에서 같은 값을 낸다.
TEST(Gcm, GhashTableMatchesClmul) {
  if (!kcrypto::ghashCpuHasPclmul()) GTEST_SKIP() << "이 CPU 는 PCLMULQDQ 가 없다 — 표 방식만 쓴다";
  std::mt19937 rng(20261023);
  for (int round = 0; round < 200; ++round) {
    uint8_t h[16], y1[16], y2[16];
    for (auto& b : h) b = static_cast<uint8_t>(rng());
    for (auto& b : y1) b = static_cast<uint8_t>(rng());
    std::memcpy(y2, y1, 16);
    std::vector<uint8_t> data(rng() % 200);
    for (auto& b : data) b = static_cast<uint8_t>(rng());
    kcrypto::Ghash table, clmul;
    table.init(h, false);
    clmul.init(h, true);
    ASSERT_FALSE(table.accelerated());
    ASSERT_TRUE(clmul.accelerated());
    table.update(y1, data.data(), data.size());
    clmul.update(y2, data.data(), data.size());
    ASSERT_EQ(toHex(y1, 16), toHex(y2, 16)) << "길이 " << data.size();
  }
}

TEST(Gcm, CApiVectorsTamperAndInPlace) {
  ASSERT_EQ(kc_init(), KC_OK);
  std::set<int> suites;
  checkApi(kctest::kAriaGcmRfc8269, true, suites);
  checkApi(kctest::kLeaGcmKcmvp, false, suites);
  EXPECT_EQ(suites, (std::set<int>{KC_SUITE_ARIA256_GCM, KC_SUITE_LEA256_GCM, KC_SUITE_ARIA128_GCM,
                                   KC_SUITE_LEA128_GCM}));
}

TEST(Gcm, ContextApiTamperAadAndCiphertext) {
  ASSERT_EQ(kc_init(), KC_OK);
  const auto& v = kctest::kAriaGcmRfc8269[1];
  const auto k = hex(v.key), iv = hex(v.iv), a = hex(v.aad), c = hex(v.ct), t = hex(v.tag);
  kc_aead_ctx* ctx = nullptr;
  ASSERT_EQ(kc_aead_new(KC_SUITE_ARIA256_GCM, k.data(), &ctx), KC_OK);
  std::vector<uint8_t> out(c.size());
  EXPECT_EQ(kc_aead_open(ctx, iv.data(), a.data(), a.size(), c.data(), c.size(), out.data(), t.data()), KC_OK);
  EXPECT_EQ(toHex(out), v.pt);
  auto badC = c;
  badC[100] ^= 1;
  EXPECT_EQ(kc_aead_open(ctx, iv.data(), a.data(), a.size(), badC.data(), badC.size(), out.data(), t.data()),
            KC_ERR_AUTH);
  EXPECT_EQ(out, std::vector<uint8_t>(c.size(), 0));
  auto badA = a;
  badA[0] ^= 0x80;
  EXPECT_EQ(kc_aead_open(ctx, iv.data(), badA.data(), badA.size(), c.data(), c.size(), out.data(), t.data()),
            KC_ERR_AUTH);
  kc_aead_free(ctx);
}

TEST(AeadContext, SealOpenAndMove) {
  ASSERT_EQ(kc_init(), KC_OK);
  const auto& v = kctest::kLeaGcmKcmvp[4];  // LEA-256
  const auto k = hex(v.key), iv = hex(v.iv), a = hex(v.aad), p = hex(v.pt);
  kcrypto::AeadContext ctx(KC_SUITE_LEA256_GCM, k.data());
  EXPECT_EQ(ctx.suite(), KC_SUITE_LEA256_GCM);
  std::vector<uint8_t> out(p.size()), back(p.size());
  uint8_t tag[16];
  ASSERT_EQ(ctx.seal(iv.data(), a.data(), a.size(), p.data(), p.size(), out.data(), tag), KC_OK);
  EXPECT_EQ(toHex(out), v.ct);
  EXPECT_EQ(toHex(tag, 16), v.tag);

  kcrypto::AeadContext moved(std::move(ctx));
  EXPECT_EQ(moved.open(iv.data(), a.data(), a.size(), out.data(), out.size(), back.data(), tag), KC_OK);
  EXPECT_EQ(back, p);
  EXPECT_EQ(ctx.seal(iv.data(), a.data(), a.size(), p.data(), p.size(), out.data(), tag), KC_ERR_PARAM);

  kcrypto::AeadContext assigned(KC_SUITE_ARIA128_GCM, k.data());
  assigned = std::move(moved);
  EXPECT_EQ(assigned.suite(), KC_SUITE_LEA256_GCM);
  EXPECT_EQ(assigned.open(iv.data(), a.data(), a.size(), out.data(), out.size(), back.data(), tag), KC_OK);
}

// PRD R1.3: AeadContext 는 원 키 사본을 들지 않는다 — 객체는 컨텍스트 포인터와 suite 뿐이고, 객체 메모리
// 어디에도 키 바이트가 없다.
TEST(AeadContext, HoldsNoKeyBytes) {
  ASSERT_EQ(kc_init(), KC_OK);
  static_assert(sizeof(kcrypto::AeadContext) <= sizeof(kc_aead_ctx*) + sizeof(kc_suite) + alignof(kc_aead_ctx*));
  uint8_t key[32];
  for (size_t i = 0; i < sizeof(key); ++i) key[i] = static_cast<uint8_t>(0xa5 ^ (i * 37));
  for (const kc_suite s : {KC_SUITE_ARIA256_GCM, KC_SUITE_LEA128_GCM}) {
    const size_t n = s == KC_SUITE_ARIA256_GCM ? 32 : 16;
    alignas(kcrypto::AeadContext) unsigned char storage[sizeof(kcrypto::AeadContext)] = {};
    auto* ctx = new (storage) kcrypto::AeadContext(s, key);
    // 키에서 연속한 4바이트 조각이 하나라도 객체 메모리에 있으면 사본이다.
    for (size_t off = 0; off + 4 <= n; ++off) {
      for (size_t at = 0; at + 4 <= sizeof(storage); ++at) {
        EXPECT_NE(std::memcmp(storage + at, key + off, 4), 0) << "키 조각 " << off << " 이 객체 " << at << " 에 있다";
      }
    }
    ctx->~AeadContext();
  }
}

// 옛 .nvb header_mac 어댑터(deprecated): 같은 키 컨텍스트끼리 같은 값, 다른 키 · 다른 메시지는 다른 값.
TEST(AeadContext, DeprecatedHeaderMacAdapter) {
  ASSERT_EQ(kc_init(), KC_OK);
  const auto k1 = hex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
  auto k2 = k1;
  k2[0] ^= 1;
  kcrypto::AeadContext a(KC_SUITE_ARIA256_GCM, k1.data()), b(KC_SUITE_ARIA256_GCM, k1.data()),
      c(KC_SUITE_ARIA256_GCM, k2.data());
  const auto msg = kctest::bytes("NVRB0001 header"), msg2 = kctest::bytes("NVRB0001 headeR");
  uint8_t ma[32], mb[32], mc[32], md[32];
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
  ASSERT_EQ(a.hmacSha256(msg.data(), msg.size(), ma), KC_OK);
  ASSERT_EQ(b.hmacSha256(msg.data(), msg.size(), mb), KC_OK);
  ASSERT_EQ(c.hmacSha256(msg.data(), msg.size(), mc), KC_OK);
  ASSERT_EQ(a.hmacSha256(msg2.data(), msg2.size(), md), KC_OK);
  kcrypto::AeadContext moved(std::move(a));
  EXPECT_EQ(a.hmacSha256(msg.data(), msg.size(), ma), KC_ERR_PARAM);
#if defined(_MSC_VER)
#pragma warning(pop)
#else
#pragma GCC diagnostic pop
#endif
  EXPECT_EQ(toHex(ma, 32), toHex(mb, 32));
  EXPECT_NE(toHex(ma, 32), toHex(mc, 32));
  EXPECT_NE(toHex(ma, 32), toHex(md, 32));
  EXPECT_NE(toHex(ma, 16), toHex(ma + 16, 16));
}

TEST(AeadContext, ThrowsOnBadSuite) {
  ASSERT_EQ(kc_init(), KC_OK);
  const uint8_t key[32] = {};
  try {
    kcrypto::AeadContext ctx(static_cast<kc_suite>(99), key);
    FAIL() << "예외가 나야 한다";
  } catch (const kcrypto::Error& e) {
    EXPECT_EQ(e.rc(), KC_ERR_PARAM);
  }
}
