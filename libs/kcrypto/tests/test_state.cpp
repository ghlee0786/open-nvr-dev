// 모듈 상태기계 시험(PRD R1.2). ctest 는 시험마다 프로세스를 따로 띄우지만, 실행 파일을 직접 돌려 한
// 프로세스에서 모두 돌아도 되게 각 시험은 주입을 풀고 APPROVED 로 되돌려 놓고 끝낸다.
#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include <kcrypto/kcrypto.h>
#include <kcrypto/kcrypto_test.h>

namespace {

// ERROR 상태에서 연산 API 가 전부 KC_ERR_STATE 인지.
void expectAllRejected() {
  uint8_t key[32] = {}, nonce[12] = {}, buf[32] = {}, out[32] = {}, tag[16] = {};
  EXPECT_EQ(kc_random(buf, sizeof(buf)), KC_ERR_STATE);
  EXPECT_EQ(kc_sha256(buf, 3, out), KC_ERR_STATE);
  EXPECT_EQ(kc_hmac_sha256(key, 32, buf, 3, out), KC_ERR_STATE);
  EXPECT_EQ(kc_pbkdf2_sha256(key, 8, buf, 8, 1, out, 32), KC_ERR_STATE);
  EXPECT_EQ(kc_aead_encrypt(KC_SUITE_ARIA256_GCM, key, nonce, nullptr, 0, buf, 16, out, tag), KC_ERR_STATE);
  EXPECT_EQ(kc_aead_decrypt(KC_SUITE_LEA256_GCM, key, nonce, nullptr, 0, buf, 16, out, tag), KC_ERR_STATE);
  kc_aead_ctx* ctx = nullptr;
  EXPECT_EQ(kc_aead_new(KC_SUITE_ARIA128_GCM, key, &ctx), KC_ERR_STATE);
  EXPECT_EQ(ctx, nullptr);
  EXPECT_EQ(kc_aead_seal(nullptr, nonce, nullptr, 0, buf, 16, out, tag), KC_ERR_STATE);
  EXPECT_EQ(kc_aead_open(nullptr, nonce, nullptr, 0, buf, 16, out, tag), KC_ERR_STATE);
  uint8_t pub[65] = {};
  EXPECT_EQ(kc_ecdh_p256_keygen(key, pub), KC_ERR_STATE);
  EXPECT_EQ(kc_ecdh_p256_shared(key, pub, out), KC_ERR_STATE);
  EXPECT_EQ(kc_kbkdf_hmac_sha256(key, 32, buf, 3, buf, 3, out, 32), KC_ERR_STATE);
  uint8_t sig[64] = {};
  EXPECT_EQ(kc_ecdsa_p256_verify(pub, buf, sig), KC_ERR_STATE);
  ctx = nullptr;
  EXPECT_EQ(kc_aead_new_derived(KC_SUITE_ARIA256_GCM, key, 32, buf, 3, buf, 3, &ctx), KC_ERR_STATE);
  EXPECT_EQ(ctx, nullptr);
  EXPECT_EQ(kc_selftest(), KC_ERR_STATE);
}

// 앞 시험이 APPROVED 를 남겼으면 운영 중 실패로 ERROR 를 만든다 — kc_init 이 자가시험을 다시 하게.
void leaveApproved() {
  if (kc_get_state() != KC_STATE_APPROVED) return;
  kc_test_inject_failure(KC_INJECT_DRBG_REPEAT);
  uint8_t b[16];
  EXPECT_EQ(kc_random(b, sizeof(b)), KC_ERR_SELFTEST);
  kc_test_inject_failure(KC_INJECT_NONE);
  ASSERT_EQ(kc_get_state(), KC_STATE_ERROR);
}

void recover() {
  kc_test_inject_failure(KC_INJECT_NONE);
  ASSERT_EQ(kc_init(), KC_OK) << kc_last_error();
  EXPECT_EQ(kc_get_state(), KC_STATE_APPROVED);
  EXPECT_STREQ(kc_last_error(), "");
  uint8_t b[32], d[32];
  EXPECT_EQ(kc_random(b, sizeof(b)), KC_OK);
  EXPECT_EQ(kc_sha256(b, sizeof(b), d), KC_OK);
}

struct InjectCase {
  int what;
  kc_rc rc;
  const char* name;
};

void PrintTo(const InjectCase& c, std::ostream* os) { *os << c.name; }

class InitFailure : public ::testing::TestWithParam<InjectCase> {};

}  // namespace

TEST(KcState, PowerOffUntilInit) {
  if (kc_get_state() != KC_STATE_POWER_OFF) GTEST_SKIP() << "같은 프로세스에서 이미 kc_init 을 불렀다";
  expectAllRejected();
  EXPECT_EQ(kc_init(), KC_OK);
  EXPECT_EQ(kc_get_state(), KC_STATE_APPROVED);
}

TEST_P(InitFailure, ErrorRejectsEverythingUntilRetry) {
  const InjectCase c = GetParam();
  leaveApproved();
  kc_test_inject_failure(c.what);
  EXPECT_EQ(kc_init(), c.rc);
  EXPECT_EQ(kc_get_state(), KC_STATE_ERROR);
  EXPECT_STRNE(kc_last_error(), "");
  expectAllRejected();
  // 주입이 남아 있으면 재시도도 실패한다.
  EXPECT_EQ(kc_init(), c.rc);
  EXPECT_EQ(kc_get_state(), KC_STATE_ERROR);
  recover();
}

INSTANTIATE_TEST_SUITE_P(Inject, InitFailure,
                         ::testing::Values(InjectCase{KC_INJECT_SELFTEST_KAT, KC_ERR_SELFTEST, "SelftestKat"},
                                           InjectCase{KC_INJECT_DRBG_REPEAT, KC_ERR_SELFTEST, "DrbgRepeat"},
                                           InjectCase{KC_INJECT_ENTROPY, KC_ERR_ENTROPY, "Entropy"}),
                         [](const ::testing::TestParamInfo<InjectCase>& i) { return std::string(i.param.name); });

TEST(KcState, DrbgRepeatDuringOperationEntersError) {
  ASSERT_EQ(kc_init(), KC_OK);
  const uint8_t key[32] = {};
  kc_aead_ctx* ctx = nullptr;
  ASSERT_EQ(kc_aead_new(KC_SUITE_ARIA256_GCM, key, &ctx), KC_OK);

  kc_test_inject_failure(KC_INJECT_DRBG_REPEAT);
  uint8_t b[64];
  std::memset(b, 0x77, sizeof(b));
  EXPECT_EQ(kc_random(b, sizeof(b)), KC_ERR_SELFTEST);
  EXPECT_EQ(std::string(reinterpret_cast<char*>(b), sizeof(b)), std::string(sizeof(b), '\0'));  // 출력은 지워진다
  EXPECT_EQ(kc_get_state(), KC_STATE_ERROR);
  EXPECT_NE(std::string(kc_last_error()).find("DRBG"), std::string::npos);

  // 이미 만든 컨텍스트도 ERROR 에서는 거부된다.
  const uint8_t nonce[12] = {};
  uint8_t tag[16];
  EXPECT_EQ(kc_aead_seal(ctx, nonce, nullptr, 0, b, 16, b, tag), KC_ERR_STATE);
  expectAllRejected();
  kc_aead_free(ctx);
  recover();
}

// KAT 가 틀리면 틀린 항목 이름이 사유에 나오고, 항목별 결과 표에도 남는다. 무결성 시험은 KAT 와 따로 돌아 통과로 남는다.
TEST(KcState, KatFailureNamesFailedItems) {
  leaveApproved();
  kc_test_inject_failure(KC_INJECT_SELFTEST_KAT);
  EXPECT_EQ(kc_init(), KC_ERR_SELFTEST);
  const std::string why = kc_last_error();
  for (const char* name : {"ARIA-128", "LEA-256", "ARIA-256-GCM", "HMAC_DRBG-reseed", "PBKDF2-HMAC-SHA256",
                           "KBKDF-HMAC-SHA256", "ECDH-P256", "ECDSA-P256"})
    EXPECT_NE(why.find(name), std::string::npos) << name << " — " << why;
  std::vector<kc_selftest_item> items(kc_selftest_report(nullptr, 0));
  ASSERT_EQ(items.size(), 15u);
  kc_selftest_report(items.data(), items.size());
  for (size_t i = 0; i + 1 < items.size(); ++i) EXPECT_EQ(items[i].result, 0) << items[i].name;
  EXPECT_STREQ(items.back().name, "integrity");
  EXPECT_EQ(items.back().result, 1);

  recover();
  kc_selftest_report(items.data(), items.size());
  for (const auto& it : items) EXPECT_EQ(it.result, 1) << it.name;
}

TEST(KcState, ManualSelftestFailureEntersError) {
  ASSERT_EQ(kc_init(), KC_OK);
  kc_test_inject_failure(KC_INJECT_SELFTEST_KAT);
  EXPECT_EQ(kc_selftest(), KC_ERR_SELFTEST);
  EXPECT_EQ(kc_get_state(), KC_STATE_ERROR);
  expectAllRejected();
  recover();
}
