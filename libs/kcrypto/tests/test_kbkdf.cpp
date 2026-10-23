// KBKDF(NIST SP 800-108 카운터 모드, PRF HMAC-SHA256) — CAVP KAT · C API, 그리고 파일 키 컨텍스트
// kc_aead_new_derived · AeadContext::derived(PRD R1.3 · R2.2).
#include <gtest/gtest.h>

#include <cstring>
#include <iterator>
#include <string_view>

#include <kcrypto/aead_context.hpp>
#include <kcrypto/detail/hmac.hpp>
#include <kcrypto/kcrypto.h>

#include "test_util.hpp"

using kctest::hex;
using kctest::toHex;

namespace {

size_t keyLen(kc_suite s) { return s == KC_SUITE_ARIA256_GCM || s == KC_SUITE_LEA256_GCM ? 32 : 16; }

constexpr kc_suite kSuites[] = {KC_SUITE_ARIA256_GCM, KC_SUITE_LEA256_GCM, KC_SUITE_ARIA128_GCM, KC_SUITE_LEA128_GCM};

struct Sealed {
  std::string ct, tag;
};

Sealed sealWith(kc_aead_ctx* ctx) {
  const uint8_t nonce[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  const auto aad = kctest::bytes("record-aad"), pt = kctest::bytes("1080p P-frame payload .........");
  std::vector<uint8_t> out(pt.size());
  uint8_t tag[16];
  EXPECT_EQ(kc_aead_seal(ctx, nonce, aad.data(), aad.size(), pt.data(), pt.size(), out.data(), tag), KC_OK);
  return {toHex(out), toHex(tag, 16)};
}

}  // namespace

TEST(Kbkdf, CavpCounterHmacSha256) {
  ASSERT_GE(std::size(kctest::kKbkdfCavp), 3u);
  for (const auto& v : kctest::kKbkdfCavp) {
    const auto ki = hex(v.ki), fixed = hex(v.fixed);
    std::vector<uint8_t> ko(v.bits / 8);
    kcrypto::kbkdfHmacSha256Fixed(ki.data(), ki.size(), fixed.data(), fixed.size(), ko.data(), ko.size());
    EXPECT_EQ(toHex(ko), v.ko);
  }
}

// C API 는 고정 입력을 Label || 0x00 || Context || [L]_32 로 만든다.
TEST(Kbkdf, CApiFixedInputLayout) {
  ASSERT_EQ(kc_init(), KC_OK);
  const auto key = hex(kctest::kKbkdfCavp[0].ki);
  const auto label = kctest::bytes("nvr-media"), context = kctest::bytes("session-1");
  std::vector<uint8_t> fixed(label);
  fixed.push_back(0x00);
  fixed.insert(fixed.end(), context.begin(), context.end());
  for (const size_t len : {16u, 32u, 44u, 96u}) {
    const uint32_t bits = static_cast<uint32_t>(len * 8);
    std::vector<uint8_t> f(fixed);
    f.insert(f.end(), {static_cast<uint8_t>(bits >> 24), static_cast<uint8_t>(bits >> 16),
                       static_cast<uint8_t>(bits >> 8), static_cast<uint8_t>(bits)});
    std::vector<uint8_t> want(len), got(len);
    kcrypto::kbkdfHmacSha256Fixed(key.data(), key.size(), f.data(), f.size(), want.data(), want.size());
    ASSERT_EQ(kc_kbkdf_hmac_sha256(key.data(), key.size(), label.data(), label.size(), context.data(), context.size(),
                                   got.data(), got.size()),
              KC_OK);
    EXPECT_EQ(toHex(got), toHex(want)) << len;
  }
  uint8_t out[32];
  EXPECT_EQ(kc_kbkdf_hmac_sha256(key.data(), key.size(), nullptr, 0, nullptr, 0, out, sizeof(out)), KC_OK);
  EXPECT_EQ(kc_kbkdf_hmac_sha256(nullptr, 0, nullptr, 0, nullptr, 0, out, sizeof(out)), KC_ERR_PARAM);
  EXPECT_EQ(kc_kbkdf_hmac_sha256(key.data(), key.size(), nullptr, 3, nullptr, 0, out, sizeof(out)), KC_ERR_PARAM);
  // 출력 길이: 1 ≤ outlen < 2^29(L 비트가 32비트 칸에 들어가야 한다)
  EXPECT_EQ(kc_kbkdf_hmac_sha256(key.data(), key.size(), nullptr, 0, nullptr, 0, out, 0), KC_ERR_PARAM);
  EXPECT_EQ(kc_kbkdf_hmac_sha256(key.data(), key.size(), nullptr, 0, nullptr, 0, out, size_t{1} << 29), KC_ERR_PARAM);
}

// kc_aead_new_derived = kc_kbkdf_hmac_sha256(suite 길이) + kc_aead_new — 같은 암호문 · 태그.
TEST(Kbkdf, AeadNewDerivedMatchesKbkdfThenAeadNew) {
  ASSERT_EQ(kc_init(), KC_OK);
  uint8_t kdk[32];
  ASSERT_EQ(kc_random(kdk, sizeof(kdk)), KC_OK);
  const std::string_view label = "nvr-rec-file/2";
  const auto context = hex("000102030405060708090a0b0c0d0e0f1011121314151617");
  for (const kc_suite s : kSuites) {
    kc_aead_ctx* derived = nullptr;
    ASSERT_EQ(kc_aead_new_derived(s, kdk, sizeof(kdk), reinterpret_cast<const uint8_t*>(label.data()), label.size(),
                                  context.data(), context.size(), &derived),
              KC_OK)
        << s;
    uint8_t key[32];
    ASSERT_EQ(kc_kbkdf_hmac_sha256(kdk, sizeof(kdk), reinterpret_cast<const uint8_t*>(label.data()), label.size(),
                                   context.data(), context.size(), key, keyLen(s)),
              KC_OK);
    kc_aead_ctx* manual = nullptr;
    ASSERT_EQ(kc_aead_new(s, key, &manual), KC_OK);
    kc_secure_zero(key, sizeof(key));

    const Sealed a = sealWith(derived), b = sealWith(manual);
    EXPECT_EQ(a.ct, b.ct) << s;
    EXPECT_EQ(a.tag, b.tag) << s;

    // 다른 context(다른 파일)는 다른 키
    const auto other = hex("ff0102030405060708090a0b0c0d0e0f1011121314151617");
    kc_aead_ctx* otherCtx = nullptr;
    ASSERT_EQ(kc_aead_new_derived(s, kdk, sizeof(kdk), reinterpret_cast<const uint8_t*>(label.data()), label.size(),
                                  other.data(), other.size(), &otherCtx),
              KC_OK);
    EXPECT_NE(sealWith(otherCtx).tag, a.tag) << s;
    kc_aead_free(otherCtx);
    kc_aead_free(derived);
    kc_aead_free(manual);
  }
}

TEST(Kbkdf, AeadNewDerivedParameterChecks) {
  ASSERT_EQ(kc_init(), KC_OK);
  const uint8_t kdk[32] = {7};
  const uint8_t label[] = {'L'}, context[] = {'C'};
  kc_aead_ctx* ctx = reinterpret_cast<kc_aead_ctx*>(1);
  EXPECT_EQ(kc_aead_new_derived(static_cast<kc_suite>(0), kdk, 32, label, 1, context, 1, &ctx), KC_ERR_PARAM);
  EXPECT_EQ(ctx, nullptr);
  EXPECT_EQ(kc_aead_new_derived(KC_SUITE_ARIA256_GCM, kdk, 32, label, 1, context, 1, nullptr), KC_ERR_PARAM);
  EXPECT_EQ(kc_aead_new_derived(KC_SUITE_ARIA256_GCM, nullptr, 32, label, 1, context, 1, &ctx), KC_ERR_PARAM);
  EXPECT_EQ(kc_aead_new_derived(KC_SUITE_ARIA256_GCM, kdk, 0, label, 1, context, 1, &ctx), KC_ERR_PARAM);
  EXPECT_EQ(kc_aead_new_derived(KC_SUITE_ARIA256_GCM, kdk, 32, nullptr, 1, context, 1, &ctx), KC_ERR_PARAM);
  EXPECT_EQ(kc_aead_new_derived(KC_SUITE_ARIA256_GCM, kdk, 32, label, 1, nullptr, 1, &ctx), KC_ERR_PARAM);
  EXPECT_EQ(ctx, nullptr);
  // 빈 label · context 는 허용(고정 입력 = 0x00 || [L]_32)
  ASSERT_EQ(kc_aead_new_derived(KC_SUITE_LEA128_GCM, kdk, 32, nullptr, 0, nullptr, 0, &ctx), KC_OK);
  EXPECT_NE(ctx, nullptr);
  kc_aead_free(ctx);
}

TEST(Kbkdf, AeadContextDerivedMatchesCApi) {
  ASSERT_EQ(kc_init(), KC_OK);
  const auto kdk = hex(kctest::kKbkdfCavp[1].ki);
  const auto context = kctest::bytes("camera/20261024/file-salt");
  for (const kc_suite s : kSuites) {
    auto ctx = kcrypto::AeadContext::derived(s, kdk, "nvr-rec-file/2", context);
    EXPECT_EQ(ctx.suite(), s);
    kc_aead_ctx* c = nullptr;
    ASSERT_EQ(kc_aead_new_derived(s, kdk.data(), kdk.size(), reinterpret_cast<const uint8_t*>("nvr-rec-file/2"), 14,
                                  context.data(), context.size(), &c),
              KC_OK);
    const uint8_t nonce[12] = {};
    const auto pt = kctest::bytes("frame");
    std::vector<uint8_t> o1(pt.size()), o2(pt.size());
    uint8_t t1[16], t2[16];
    ASSERT_EQ(ctx.seal(nonce, nullptr, 0, pt.data(), pt.size(), o1.data(), t1), KC_OK);
    ASSERT_EQ(kc_aead_seal(c, nonce, nullptr, 0, pt.data(), pt.size(), o2.data(), t2), KC_OK);
    EXPECT_EQ(toHex(o1), toHex(o2));
    EXPECT_EQ(toHex(t1, 16), toHex(t2, 16));
    kc_aead_free(c);
  }
  try {
    (void)kcrypto::AeadContext::derived(KC_SUITE_ARIA256_GCM, {}, "x", {});
    FAIL() << "빈 KDK 는 예외가 나야 한다";
  } catch (const kcrypto::Error& e) {
    EXPECT_EQ(e.rc(), KC_ERR_PARAM);
  }
}
