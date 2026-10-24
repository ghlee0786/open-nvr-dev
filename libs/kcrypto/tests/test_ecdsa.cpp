// ECDSA P-256 서명 검증(PRD R1.1 · R1.3 · R21.8) — CAVP SigVer 와 C API 의 형식 · 범위 검사.
#include <gtest/gtest.h>

#include <cstring>

#include <kcrypto/detail/p256.hpp>
#include <kcrypto/detail/sha256.hpp>
#include <kcrypto/kcrypto.h>

#include "test_util.hpp"

using kctest::hex;

namespace {

std::vector<uint8_t> digest(const char* msgHex) {
  const auto m = hex(msgHex);
  std::vector<uint8_t> h(32);
  kcrypto::Sha256::hash(m.data(), m.size(), h.data());
  return h;
}

// CAVP SigVer 넷째 벡터(Result = P)
const kctest::EcdsaVec& goodVector() {
  const auto& v = kctest::kEcdsaP256SigVer[3];
  EXPECT_TRUE(v.ok);
  return v;
}

}  // namespace

TEST(EcdsaP256, CavpSigVer) {
  size_t accepted = 0;
  for (const auto& v : kctest::kEcdsaP256SigVer) {
    const auto h = digest(v.msg), pub = hex(v.pub), sig = hex(v.sig);
    EXPECT_EQ(kcrypto::p256::ecdsaVerify(pub.data(), h.data(), sig.data()), v.ok) << v.sig;
    accepted += v.ok ? 1 : 0;
  }
  EXPECT_EQ(accepted, 3u);  // [P-256,SHA-256] 의 P 는 3개
}

// C API: 맞으면 KC_OK, 틀린 서명은 KC_ERR_AUTH. 어느 쪽이든 모듈은 APPROVED 그대로다.
TEST(EcdsaP256, CApiAcceptsValidAndRejectsTampered) {
  ASSERT_EQ(kc_init(), KC_OK);
  for (const auto& v : kctest::kEcdsaP256SigVer) {
    const auto m = hex(v.msg), pub = hex(v.pub), sig = hex(v.sig);
    uint8_t h[32];
    ASSERT_EQ(kc_sha256(m.data(), m.size(), h), KC_OK);
    EXPECT_EQ(kc_ecdsa_p256_verify(pub.data(), h, sig.data()), v.ok ? KC_OK : KC_ERR_AUTH) << v.sig;
  }

  const auto& v = goodVector();
  auto h = digest(v.msg), pub = hex(v.pub), sig = hex(v.sig);
  ASSERT_EQ(kc_ecdsa_p256_verify(pub.data(), h.data(), sig.data()), KC_OK);
  // 해시 · r · s 의 아무 비트 하나만 바뀌어도 거부한다.
  for (size_t bit : {0u, 77u, 255u}) {
    h[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
    EXPECT_EQ(kc_ecdsa_p256_verify(pub.data(), h.data(), sig.data()), KC_ERR_AUTH) << "hash bit " << bit;
    h[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
  }
  for (size_t bit : {0u, 255u, 256u, 511u}) {
    sig[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
    EXPECT_EQ(kc_ecdsa_p256_verify(pub.data(), h.data(), sig.data()), KC_ERR_AUTH) << "sig bit " << bit;
    sig[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
  }
  // 다른 (곡선 위의) 공개키로는 거부
  const auto other = hex(kctest::kEcdsaP256SigVer[4].pub);
  EXPECT_EQ(kc_ecdsa_p256_verify(other.data(), h.data(), sig.data()), KC_ERR_AUTH);
  EXPECT_EQ(kc_get_state(), KC_STATE_APPROVED);
}

// 서명 (r, s) 는 [1, n-1] 안이어야 한다(FIPS 186-4 6.4.2) — 밖이면 틀린 서명(KC_ERR_AUTH).
TEST(EcdsaP256, RejectsSignatureOutOfRange) {
  ASSERT_EQ(kc_init(), KC_OK);
  const auto& v = goodVector();
  const auto h = digest(v.msg), pub = hex(v.pub), good = hex(v.sig);
  const auto n = hex("ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551");
  const std::vector<uint8_t> zero(32, 0);
  for (int which = 0; which < 2; ++which) {
    for (const auto* bad : {&zero, &n}) {
      auto sig = good;
      std::memcpy(sig.data() + 32 * which, bad->data(), 32);
      EXPECT_FALSE(kcrypto::p256::ecdsaVerify(pub.data(), h.data(), sig.data()));
      EXPECT_EQ(kc_ecdsa_p256_verify(pub.data(), h.data(), sig.data()), KC_ERR_AUTH);
    }
  }
  // r = 2^256 - 1(> n)
  std::vector<uint8_t> all(32, 0xff);
  auto sig = good;
  std::memcpy(sig.data(), all.data(), 32);
  EXPECT_EQ(kc_ecdsa_p256_verify(pub.data(), h.data(), sig.data()), KC_ERR_AUTH);
  EXPECT_EQ(kc_get_state(), KC_STATE_APPROVED);
}

// 형식 오류(널 · 압축 형식 · 좌표 ≥ p · 곡선 밖 · 무한원점 흉내)는 그 호출만 KC_ERR_PARAM, 모듈은 APPROVED(PRD R1.2).
TEST(EcdsaP256, FormatErrorsAreParamAndKeepState) {
  ASSERT_EQ(kc_init(), KC_OK);
  const auto& v = goodVector();
  const auto h = digest(v.msg), good = hex(v.pub), sig = hex(v.sig);

  EXPECT_EQ(kc_ecdsa_p256_verify(nullptr, h.data(), sig.data()), KC_ERR_PARAM);
  EXPECT_EQ(kc_ecdsa_p256_verify(good.data(), nullptr, sig.data()), KC_ERR_PARAM);
  EXPECT_EQ(kc_ecdsa_p256_verify(good.data(), h.data(), nullptr), KC_ERR_PARAM);

  auto offCurve = good;
  offCurve[64] ^= 1;
  EXPECT_FALSE(kcrypto::p256::ecdsaVerify(offCurve.data(), h.data(), sig.data()));
  EXPECT_EQ(kc_ecdsa_p256_verify(offCurve.data(), h.data(), sig.data()), KC_ERR_PARAM);

  auto compressed = good;
  compressed[0] = 0x03;
  EXPECT_EQ(kc_ecdsa_p256_verify(compressed.data(), h.data(), sig.data()), KC_ERR_PARAM);

  // 좌표 범위: x = p · y = p(곡선 위 여부와 관계없이 범위 검사로 거부)
  const auto p = hex("ffffffff00000001000000000000000000000000ffffffffffffffffffffffff");
  for (size_t off : {1u, 33u}) {
    auto big = good;
    std::memcpy(big.data() + off, p.data(), 32);
    EXPECT_EQ(kc_ecdsa_p256_verify(big.data(), h.data(), sig.data()), KC_ERR_PARAM) << off;
  }
  // y 를 p - y 로 바꾼 -Q 는 곡선 위의 정상 공개키라 형식 오류가 아니고 서명만 틀린다.
  auto negQ = good;
  {
    uint32_t borrow = 0;
    for (int i = 31; i >= 0; --i) {
      const uint32_t d = uint32_t{p[i]} - negQ[33 + i] - borrow;
      negQ[33 + i] = static_cast<uint8_t>(d);
      borrow = (d >> 8) & 1;
    }
  }
  EXPECT_EQ(kc_ecdsa_p256_verify(negQ.data(), h.data(), sig.data()), KC_ERR_AUTH);

  std::vector<uint8_t> zero(65, 0);
  zero[0] = 0x04;
  EXPECT_EQ(kc_ecdsa_p256_verify(zero.data(), h.data(), sig.data()), KC_ERR_PARAM);

  EXPECT_EQ(kc_get_state(), KC_STATE_APPROVED);
  EXPECT_EQ(kc_ecdsa_p256_verify(good.data(), h.data(), sig.data()), KC_OK);
}
