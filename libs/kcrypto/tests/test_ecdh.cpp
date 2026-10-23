// ECDH P-256(PRD R17.3) — CAVP KAT 와 C API. KBKDF 는 test_kbkdf.cpp.
#include <gtest/gtest.h>

#include <cstring>

#include <kcrypto/detail/p256.hpp>
#include <kcrypto/kcrypto.h>

#include "test_util.hpp"

using kctest::hex;
using kctest::toHex;

TEST(EcdhP256, CavpCdhPrimitive) {
  for (const auto& v : kctest::kEcdhP256Cavp) {
    const auto d = hex(v.d), peer = hex(v.peer);
    uint8_t pub[65], z[32];
    ASSERT_TRUE(kcrypto::p256::publicKey(d.data(), pub)) << v.d;
    EXPECT_EQ(toHex(pub, 65), v.pub);
    EXPECT_TRUE(kcrypto::p256::validPublicKey(peer.data()));
    ASSERT_TRUE(kcrypto::p256::sharedSecret(d.data(), peer.data(), z)) << v.d;
    EXPECT_EQ(toHex(z, 32), v.z);
  }
}

TEST(EcdhP256, CApiAgreesAndMatchesCavp) {
  ASSERT_EQ(kc_init(), KC_OK);
  const auto& v = kctest::kEcdhP256Cavp[1];
  const auto d = hex(v.d), peer = hex(v.peer);
  uint8_t z[32];
  ASSERT_EQ(kc_ecdh_p256_shared(d.data(), peer.data(), z), KC_OK);
  EXPECT_EQ(toHex(z, 32), v.z);

  // 양쪽이 만든 키 쌍으로 같은 공유 비밀에 닿는다.
  uint8_t a[32], apub[65], b[32], bpub[65], za[32], zb[32];
  ASSERT_EQ(kc_ecdh_p256_keygen(a, apub), KC_OK);
  ASSERT_EQ(kc_ecdh_p256_keygen(b, bpub), KC_OK);
  EXPECT_NE(toHex(a, 32), toHex(b, 32));
  EXPECT_EQ(apub[0], 0x04);
  EXPECT_TRUE(kcrypto::p256::validPublicKey(apub));
  ASSERT_EQ(kc_ecdh_p256_shared(a, bpub, za), KC_OK);
  ASSERT_EQ(kc_ecdh_p256_shared(b, apub, zb), KC_OK);
  EXPECT_EQ(toHex(za, 32), toHex(zb, 32));
  kc_secure_zero(a, sizeof(a));
  kc_secure_zero(b, sizeof(b));
}

// SP 800-56A 5.6.2.3.4 공개키 검증 · 개인키 범위
TEST(EcdhP256, RejectsInvalidKeys) {
  ASSERT_EQ(kc_init(), KC_OK);
  const auto& v = kctest::kEcdhP256Cavp[0];
  const auto d = hex(v.d);
  uint8_t z[32];

  auto offCurve = hex(v.peer);
  offCurve[64] ^= 1;
  EXPECT_FALSE(kcrypto::p256::validPublicKey(offCurve.data()));
  EXPECT_EQ(kc_ecdh_p256_shared(d.data(), offCurve.data(), z), KC_ERR_PARAM);
  EXPECT_EQ(toHex(z, 32), std::string(64, '0'));  // 실패하면 출력은 0

  auto compressed = hex(v.peer);
  compressed[0] = 0x02;
  EXPECT_EQ(kc_ecdh_p256_shared(d.data(), compressed.data(), z), KC_ERR_PARAM);

  // x ≥ p: x = p(곡선 위 여부와 관계없이 범위 검사로 거부)
  auto bigX = hex(v.peer);
  const auto p = hex("ffffffff00000001000000000000000000000000ffffffffffffffffffffffff");
  std::memcpy(bigX.data() + 1, p.data(), 32);
  EXPECT_FALSE(kcrypto::p256::validPublicKey(bigX.data()));

  // 무한원점을 흉내 낸 모두 0 인 좌표
  std::vector<uint8_t> zero(65, 0);
  zero[0] = 0x04;
  EXPECT_EQ(kc_ecdh_p256_shared(d.data(), zero.data(), z), KC_ERR_PARAM);

  // 개인키 0 · n · n+1 은 범위 밖, n-1 은 안
  const auto peer = hex(v.peer);
  const std::vector<uint8_t> d0(32, 0);
  const auto n = hex("ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551");
  auto n1 = n;
  n1[31] += 1;
  auto nm1 = n;
  nm1[31] -= 1;
  EXPECT_EQ(kc_ecdh_p256_shared(d0.data(), peer.data(), z), KC_ERR_PARAM);
  EXPECT_EQ(kc_ecdh_p256_shared(n.data(), peer.data(), z), KC_ERR_PARAM);
  EXPECT_EQ(kc_ecdh_p256_shared(n1.data(), peer.data(), z), KC_ERR_PARAM);
  EXPECT_EQ(kc_ecdh_p256_shared(nm1.data(), peer.data(), z), KC_OK);

  // (n-1)·G = -G: x 는 G 와 같다
  uint8_t pub[65];
  ASSERT_TRUE(kcrypto::p256::publicKey(nm1.data(), pub));
  EXPECT_EQ(toHex(pub + 1, 32), "6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296");

  EXPECT_EQ(kc_ecdh_p256_keygen(nullptr, pub), KC_ERR_PARAM);
  EXPECT_EQ(kc_ecdh_p256_shared(d.data(), nullptr, z), KC_ERR_PARAM);
}
