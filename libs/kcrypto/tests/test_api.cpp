#include <gtest/gtest.h>

#include <cstring>

#include <kcrypto/kcrypto.h>

#include "test_util.hpp"

TEST(KcApi, InitIsIdempotentAndApproved) {
  ASSERT_EQ(kc_init(), KC_OK);
  EXPECT_EQ(kc_get_state(), KC_STATE_APPROVED);
  EXPECT_EQ(kc_init(), KC_OK);  // 이미 APPROVED 면 바로 OK
  EXPECT_STREQ(kc_last_error(), "");
  EXPECT_EQ(kc_selftest(), KC_OK);
  EXPECT_EQ(kc_get_state(), KC_STATE_APPROVED);
}

TEST(KcApi, RandomProducesDistinctOutput) {
  ASSERT_EQ(kc_init(), KC_OK);
  std::vector<uint8_t> a(5000), b(5000);
  ASSERT_EQ(kc_random(a.data(), a.size()), KC_OK);
  ASSERT_EQ(kc_random(b.data(), b.size()), KC_OK);
  EXPECT_NE(a, b);
  EXPECT_NE(a, std::vector<uint8_t>(a.size(), 0));
  EXPECT_EQ(kc_random(nullptr, 0), KC_OK);
  EXPECT_EQ(kc_random(nullptr, 1), KC_ERR_PARAM);
  // 재시드 주기(생성 호출 2^16 번)를 넘겨도 계속 나온다.
  uint8_t x[1];
  for (int i = 0; i < 70000; ++i) ASSERT_EQ(kc_random(x, 1), KC_OK);
  EXPECT_EQ(kc_get_state(), KC_STATE_APPROVED);
}

TEST(KcApi, AeadParameterChecks) {
  ASSERT_EQ(kc_init(), KC_OK);
  const uint8_t key[32] = {}, nonce[12] = {};
  uint8_t buf[16] = {}, tag[16];
  kc_aead_ctx* ctx = reinterpret_cast<kc_aead_ctx*>(1);
  EXPECT_EQ(kc_aead_new(static_cast<kc_suite>(0), key, &ctx), KC_ERR_PARAM);
  EXPECT_EQ(ctx, nullptr);
  EXPECT_EQ(kc_aead_new(KC_SUITE_ARIA256_GCM, nullptr, &ctx), KC_ERR_PARAM);
  EXPECT_EQ(kc_aead_new(KC_SUITE_ARIA256_GCM, key, nullptr), KC_ERR_PARAM);
  EXPECT_EQ(kc_aead_encrypt(KC_SUITE_LEA128_GCM, key, nullptr, nullptr, 0, buf, 16, buf, tag), KC_ERR_PARAM);
  EXPECT_EQ(kc_aead_encrypt(KC_SUITE_LEA128_GCM, key, nonce, nullptr, 4, buf, 16, buf, tag), KC_ERR_PARAM);
  EXPECT_EQ(kc_aead_encrypt(KC_SUITE_LEA128_GCM, key, nonce, nullptr, 0, nullptr, 16, buf, tag), KC_ERR_PARAM);
  EXPECT_EQ(kc_aead_seal(nullptr, nonce, nullptr, 0, buf, 16, buf, tag), KC_ERR_PARAM);
  // 빈 평문 · 빈 AAD 도 태그만으로 동작한다.
  ASSERT_EQ(kc_aead_encrypt(KC_SUITE_ARIA128_GCM, key, nonce, nullptr, 0, nullptr, 0, nullptr, tag), KC_OK);
  EXPECT_EQ(kc_aead_decrypt(KC_SUITE_ARIA128_GCM, key, nonce, nullptr, 0, nullptr, 0, nullptr, tag), KC_OK);
  tag[0] ^= 1;
  EXPECT_EQ(kc_aead_decrypt(KC_SUITE_ARIA128_GCM, key, nonce, nullptr, 0, nullptr, 0, nullptr, tag), KC_ERR_AUTH);
  kc_aead_free(nullptr);
}

// 형상 식별: "kcrypto <버전> <빌드 식별자> <검증대상 모드>" — 상태와 관계없이 읽힌다.
TEST(KcApi, ModuleInfoIdentifiesBuild) {
  const std::string info = kc_module_info();
  std::vector<std::string> parts;
  for (size_t pos = 0; pos <= info.size();) {
    const size_t sp = info.find(' ', pos);
    parts.push_back(info.substr(pos, sp == std::string::npos ? std::string::npos : sp - pos));
    if (sp == std::string::npos) break;
    pos = sp + 1;
  }
  ASSERT_EQ(parts.size(), 4u) << info;
  EXPECT_EQ(parts[0], "kcrypto");
  EXPECT_FALSE(parts[1].empty());
  EXPECT_FALSE(parts[2].empty());
  EXPECT_EQ(parts[3], "approved-only");
}

TEST(KcApi, SecureZeroClearsBuffer) {
  uint8_t buf[64];
  std::memset(buf, 0x5a, sizeof(buf));
  kc_secure_zero(buf, sizeof(buf));
  EXPECT_EQ(std::vector<uint8_t>(buf, buf + sizeof(buf)), std::vector<uint8_t>(sizeof(buf), 0));
  kc_secure_zero(nullptr, 10);
}
