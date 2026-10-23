#include <gtest/gtest.h>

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

TEST(AeadContext, SealOpenMoveAndHmac) {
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

  const auto msg = kctest::bytes("NVRB0001 header");
  uint8_t m1[32], m2[32];
  ASSERT_EQ(moved.hmacSha256(msg.data(), msg.size(), m1), KC_OK);
  ASSERT_EQ(kc_hmac_sha256(k.data(), k.size(), msg.data(), msg.size(), m2), KC_OK);
  EXPECT_EQ(toHex(m1, 32), toHex(m2, 32));

  kcrypto::AeadContext assigned(KC_SUITE_ARIA128_GCM, k.data());
  assigned = std::move(moved);
  EXPECT_EQ(assigned.suite(), KC_SUITE_LEA256_GCM);
  EXPECT_EQ(assigned.open(iv.data(), a.data(), a.size(), out.data(), out.size(), back.data(), tag), KC_OK);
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
