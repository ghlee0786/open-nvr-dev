// 모듈 상태기계(PRD R1.2)와 C API(R1.3).
//   POWER_OFF ─kc_init()─▶ SELF_TEST ─통과─▶ APPROVED ─조건부 시험 실패─▶ ERROR ─kc_init() 재시도만
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>

#include <kcrypto/detail/aria.hpp>
#include <kcrypto/detail/bytes.hpp>
#include <kcrypto/detail/gcm.hpp>
#include <kcrypto/detail/hmac.hpp>
#include <kcrypto/detail/hmac_drbg.hpp>
#include <kcrypto/detail/lea.hpp>
#include <kcrypto/detail/p256.hpp>
#include <kcrypto/detail/sha256.hpp>
#include <kcrypto/kcrypto.h>
#include <nvr_buildinfo.h>

#include "internal.h"

struct kc_aead_ctx {
  std::unique_ptr<kcrypto::Gcm<kcrypto::Aria>> aria;
  std::unique_ptr<kcrypto::Gcm<kcrypto::Lea>> lea;
};

namespace {

using kcrypto::Aria;
using kcrypto::Gcm;
using kcrypto::HmacDrbg;
using kcrypto::Lea;

// 운영 DRBG 를 이 횟수의 생성 호출마다 새 엔트로피로 재시드한다(SP 800-90A 상한 2^48 보다 훨씬 짧게).
constexpr uint64_t kReseedEvery = uint64_t{1} << 16;
constexpr char kPersonalization[] = "kcrypto nvr HMAC_DRBG";

std::atomic<int> g_state{KC_STATE_POWER_OFF};
#ifdef NVR_TEST_HOOKS
std::atomic<int> g_inject{KC_INJECT_NONE};
#endif

// 자가시험 항목: KAT(kKatCount) 다음 맨 뒤가 무결성 시험(PRD R1.2 의 15번).
constexpr size_t kSelftestCount = kcrypto::internal::kKatCount + 1;
constexpr char kIntegrityTestName[] = "integrity";

// 상태 전이 · 운영 DRBG · 마지막 오류 · 자가시험 결과 표를 지킨다. 알고리즘 연산 자체는 잠그지 않는다.
std::mutex g_mu;
std::string g_lastError;
HmacDrbg g_drbg;
uint8_t g_prevBlock[32];  // DRBG 연속 출력 시험의 직전 블록
// 1 통과 · 0 실패 · -1 아직 안 함
std::array<int, kSelftestCount> g_selftest = [] {
  std::array<int, kSelftestCount> a{};
  a.fill(-1);
  return a;
}();

bool approved() { return g_state.load(std::memory_order_acquire) == KC_STATE_APPROVED; }

// g_mu 를 쥐고 부른다. 모든 비밀 상태를 지우고 ERROR 로 간다.
void enterError(const std::string& why) {
  g_lastError = why;
  g_drbg.clear();
  kc_secure_zero(g_prevBlock, sizeof(g_prevBlock));
  g_state.store(KC_STATE_ERROR, std::memory_order_release);
}

// g_mu 를 쥐고 부른다. 엔트로피 32B(+인스턴스화 때 논스 16B)로 운영 DRBG 를 만들거나 재시드한다.
kc_rc seedDrbg(bool instantiate) {
  uint8_t seed[48];
  std::string why;
  const size_t need = instantiate ? 48 : 32;
  const kc_rc rc = kcrypto::internal::entropyGet(seed, need, why);
  if (rc != KC_OK) {
    enterError(why);
    return rc;
  }
  if (instantiate) {
    g_drbg.instantiate(seed, 32, seed + 32, 16, reinterpret_cast<const uint8_t*>(kPersonalization),
                       sizeof(kPersonalization) - 1);
  } else {
    g_drbg.reseed(seed, 32, nullptr, 0);
  }
  kc_secure_zero(seed, sizeof(seed));
  return KC_OK;
}

// g_mu 를 쥐고 부른다. 32바이트 블록마다 직전 블록과 비교한다(같으면 ERROR).
bool continuousOk(const uint8_t block[32]) {
  const uint8_t* cur = block;
  if (kcrypto::internal::injected() == KC_INJECT_DRBG_REPEAT) cur = g_prevBlock;  // 같은 블록을 다시 낸 DRBG 흉내
  const bool repeated = std::memcmp(cur, g_prevBlock, 32) == 0;
  std::memmove(g_prevBlock, cur, 32);
  return !repeated;
}

// g_mu 를 쥐고 부른다. 실패하면 out 을 지우고 모듈은 ERROR 로 간다.
kc_rc drbgOutput(uint8_t* out, size_t n) {
  uint8_t buf[1024];
  uint8_t* const start = out;
  const size_t total = n;
  kc_rc rc = KC_OK;
  while (n > 0 && rc == KC_OK) {
    if (g_drbg.reseedCounter() > kReseedEvery && (rc = seedDrbg(false)) != KC_OK) break;
    const size_t want = n < sizeof(buf) ? n : sizeof(buf);
    const size_t blocks = (want + 31) / 32;
    if (!g_drbg.generate(buf, blocks * 32)) {
      enterError("HMAC_DRBG 생성 실패");
      rc = KC_ERR_SELFTEST;
      break;
    }
    for (size_t i = 0; i < blocks; ++i) {
      if (!continuousOk(buf + 32 * i)) {
        enterError("조건부 시험 실패: DRBG 연속 출력 비교(같은 블록 반복)");
        rc = KC_ERR_SELFTEST;
        break;
      }
    }
    if (rc != KC_OK) break;
    std::memcpy(out, buf, want);
    out += want;
    n -= want;
  }
  kc_secure_zero(buf, sizeof(buf));
  if (rc != KC_OK) kc_secure_zero(start, total);
  return rc;
}

// g_mu 를 쥐고 부른다. 개발 빌드는 경고만(warning 에 남긴다), KC_STRICT_INTEGRITY 빌드는 실패로 본다.
// 결과 표에는 어느 빌드든 실제 비교 결과를 남긴다.
bool integrityPasses(std::string& why, std::string& warning) {
  std::string reason;
  const bool match = kcrypto::internal::integrityMatches(reason);
  g_selftest[kSelftestCount - 1] = match ? 1 : 0;
  if (match) return true;
#ifdef KC_STRICT_INTEGRITY
  (void)warning;
  why = (why.empty() ? "자가시험 실패: " : why + " · ") + reason;
  return false;
#else
  (void)why;
  warning = "경고(개발 빌드라 계속함): " + reason;
  static bool printed = false;
  if (!printed) {
    std::fprintf(stderr, "kcrypto %s\n", warning.c_str());
    printed = true;
  }
  return true;
#endif
}

size_t suiteKeyLen(kc_suite s) {
  switch (s) {
    case KC_SUITE_ARIA256_GCM:
    case KC_SUITE_LEA256_GCM:
      return 32;
    case KC_SUITE_ARIA128_GCM:
    case KC_SUITE_LEA128_GCM:
      return 16;
  }
  return 0;
}

bool suiteIsAria(kc_suite s) { return s == KC_SUITE_ARIA256_GCM || s == KC_SUITE_ARIA128_GCM; }

bool aeadArgsOk(const uint8_t* nonce, const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n,
                const uint8_t* out, const uint8_t* tag) {
  if (nonce == nullptr || tag == nullptr) return false;
  if (aadn > 0 && aad == nullptr) return false;
  if (n > 0 && (in == nullptr || out == nullptr)) return false;
  return static_cast<uint64_t>(n) <= Gcm<Aria>::kMaxBytes;
}

// keyLen 은 suite 에 맞는 길이(호출자가 확인). 키는 키 스케줄로만 남고 key 버퍼는 호출자가 지운다.
kc_rc newAead(kc_suite s, const uint8_t* key, size_t keyLen, kc_aead_ctx** ctx) {
  std::unique_ptr<kc_aead_ctx> c(new (std::nothrow) kc_aead_ctx);
  if (!c) return KC_ERR_PARAM;
  bool ok;
  if (suiteIsAria(s)) {
    c->aria.reset(new (std::nothrow) Gcm<Aria>);
    ok = c->aria && c->aria->setKey(key, keyLen);
  } else {
    c->lea.reset(new (std::nothrow) Gcm<Lea>);
    ok = c->lea && c->lea->setKey(key, keyLen);
  }
  if (!ok) return KC_ERR_PARAM;
  *ctx = c.release();
  return KC_OK;
}

// g_mu 를 쥐고 부른다. KAT 를 모두 돌린 뒤 무결성 시험까지 해 결과 표를 채운다(앞 항목이 틀려도 끝까지).
bool selftestPasses(std::string& why, std::string& warning) {
  const bool kats = kcrypto::internal::runKats(g_selftest.data(), why);
  const bool integrity = integrityPasses(why, warning);
  return kats && integrity;
}

}  // namespace

#ifdef NVR_TEST_HOOKS
namespace kcrypto::internal {
int injected() { return g_inject.load(); }
}  // namespace kcrypto::internal
#endif

extern "C" {

#ifdef NVR_TEST_HOOKS
void kc_test_inject_failure(int what) { g_inject.store(what); }
#endif

kc_rc kc_init(void) {
  std::lock_guard<std::mutex> lock(g_mu);
  if (approved()) return KC_OK;
  g_state.store(KC_STATE_SELF_TEST, std::memory_order_release);
  g_drbg.clear();

  std::string why, warning;
  if (!selftestPasses(why, warning)) {
    enterError(why);
    return KC_ERR_SELFTEST;
  }
  kc_rc rc = kcrypto::internal::entropyStartup(why);
  if (rc != KC_OK) {
    enterError(why);
    return rc;
  }
  if ((rc = seedDrbg(true)) != KC_OK) return rc;
  // 연속 출력 시험: 첫 블록은 비교 기준으로만 쓰고 버린 뒤, 한 블록을 더 만들어 실제로 비교해 본다.
  if (!g_drbg.generate(g_prevBlock, sizeof(g_prevBlock))) {
    enterError("HMAC_DRBG 생성 실패");
    return KC_ERR_SELFTEST;
  }
  uint8_t probe[32];
  rc = drbgOutput(probe, sizeof(probe));
  kc_secure_zero(probe, sizeof(probe));
  if (rc != KC_OK) return rc;

  g_lastError = warning;  // 개발 빌드의 무결성 불일치는 APPROVED 이면서 경고로 남는다
  g_state.store(KC_STATE_APPROVED, std::memory_order_release);
  return KC_OK;
}

kc_state kc_get_state(void) { return static_cast<kc_state>(g_state.load(std::memory_order_acquire)); }

const char* kc_last_error(void) {
  // 다른 스레드가 바꿔도 돌려준 포인터가 살아 있도록 스레드마다 사본을 둔다.
  thread_local std::string copy;
  std::lock_guard<std::mutex> lock(g_mu);
  copy = g_lastError;
  return copy.c_str();
}

kc_rc kc_selftest(void) {
  std::lock_guard<std::mutex> lock(g_mu);
  if (!approved()) return KC_ERR_STATE;
  // 운영 중 재시험은 상태를 SELF_TEST 로 내리지 않는다 — 녹화 스레드의 암호화가 그동안 거부되지 않게.
  std::string why, warning;
  if (!selftestPasses(why, warning)) {
    enterError(why);
    return KC_ERR_SELFTEST;
  }
  return KC_OK;
}

const char* kc_module_info(void) {
  // 빌드 식별자 = 제품 이름 · 버전 · 빌드 번호 · 커밋 앞 12자(PRD R17.1 · R21.1, 예: NVR-0.1.0-b0042-337a874abcde).
  // 값은 nvr_buildinfo.h(cmake/NvrBuildInfo.cmake)에서 오고, 빌드 번호를 bNNNN 으로 쓰려고 처음 부를 때 한 번 만든다.
  static const std::string info = [] {
    char id[96];
    std::snprintf(id, sizeof(id), "%s-%s-b%04d-%.12s", NVR_PRODUCT_NAME, NVR_PRODUCT_VERSION, NVR_BUILD_NUMBER,
                  NVR_GIT_COMMIT);
#ifdef KC_STRICT_INTEGRITY
    const char* mode = "strict";
#else
    const char* mode = "dev";
#endif
    return std::string("kcrypto " KC_MODULE_VERSION " ") + id + " approved-only " + mode;
  }();
  return info.c_str();
}

size_t kc_selftest_report(kc_selftest_item* items, size_t cap) {
  if (items == nullptr) return kSelftestCount;
  std::lock_guard<std::mutex> lock(g_mu);
  for (size_t i = 0; i < cap && i < kSelftestCount; ++i) {
    items[i].name = i < kcrypto::internal::kKatCount ? kcrypto::internal::kKatNames[i] : kIntegrityTestName;
    items[i].result = g_selftest[i];
  }
  return kSelftestCount;
}

kc_rc kc_random(uint8_t* out, size_t n) {
  if (!approved()) return KC_ERR_STATE;
  if (n == 0) return KC_OK;
  if (out == nullptr) return KC_ERR_PARAM;
  std::lock_guard<std::mutex> lock(g_mu);
  if (!approved()) return KC_ERR_STATE;
  return drbgOutput(out, n);
}

kc_rc kc_sha256(const uint8_t* m, size_t n, uint8_t out[32]) {
  if (!approved()) return KC_ERR_STATE;
  if ((n > 0 && m == nullptr) || out == nullptr) return KC_ERR_PARAM;
  kcrypto::Sha256::hash(m, n, out);
  return KC_OK;
}

kc_rc kc_hmac_sha256(const uint8_t* k, size_t kn, const uint8_t* m, size_t n, uint8_t out[32]) {
  if (!approved()) return KC_ERR_STATE;
  if ((kn > 0 && k == nullptr) || (n > 0 && m == nullptr) || out == nullptr) return KC_ERR_PARAM;
  kcrypto::Hmac::compute(k, kn, m, n, out);
  return KC_OK;
}

kc_rc kc_pbkdf2_sha256(const uint8_t* pw, size_t pwn, const uint8_t* salt, size_t sn, uint32_t iter, uint8_t* out,
                       size_t outn) {
  if (!approved()) return KC_ERR_STATE;
  if ((pwn > 0 && pw == nullptr) || (sn > 0 && salt == nullptr) || iter == 0 || out == nullptr || outn == 0)
    return KC_ERR_PARAM;
  kcrypto::pbkdf2Sha256(pw, pwn, salt, sn, iter, out, outn);
  return KC_OK;
}

kc_rc kc_aead_new(kc_suite s, const uint8_t* key, kc_aead_ctx** ctx) {
  if (!approved()) return KC_ERR_STATE;
  if (ctx == nullptr) return KC_ERR_PARAM;
  *ctx = nullptr;
  const size_t keyLen = suiteKeyLen(s);
  if (key == nullptr || keyLen == 0) return KC_ERR_PARAM;
  return newAead(s, key, keyLen, ctx);
}

kc_rc kc_aead_new_derived(kc_suite s, const uint8_t* kdk, size_t kdkn, const uint8_t* label, size_t ln,
                          const uint8_t* context, size_t cn, kc_aead_ctx** ctx) {
  if (!approved()) return KC_ERR_STATE;
  if (ctx == nullptr) return KC_ERR_PARAM;
  *ctx = nullptr;
  const size_t keyLen = suiteKeyLen(s);
  if (keyLen == 0 || kdk == nullptr || kdkn == 0 || (ln > 0 && label == nullptr) || (cn > 0 && context == nullptr))
    return KC_ERR_PARAM;
  // 유도한 파일 키는 이 버퍼에만 잠깐 있고, 키 스케줄을 만든 즉시 지운다(모듈 밖으로 나가지 않는다).
  uint8_t key[32];
  kcrypto::kbkdfHmacSha256(kdk, kdkn, label, ln, context, cn, key, keyLen);
  const kc_rc rc = newAead(s, key, keyLen, ctx);
  kc_secure_zero(key, sizeof(key));
  return rc;
}

kc_rc kc_aead_seal(kc_aead_ctx* ctx, const uint8_t nonce[12], const uint8_t* aad, size_t aadn, const uint8_t* in,
                   size_t n, uint8_t* out, uint8_t tag[16]) {
  if (!approved()) return KC_ERR_STATE;
  if (ctx == nullptr || !aeadArgsOk(nonce, aad, aadn, in, n, out, tag)) return KC_ERR_PARAM;
  if (ctx->aria) {
    ctx->aria->seal(nonce, aad, aadn, in, n, out, tag);
  } else {
    ctx->lea->seal(nonce, aad, aadn, in, n, out, tag);
  }
  return KC_OK;
}

kc_rc kc_aead_open(kc_aead_ctx* ctx, const uint8_t nonce[12], const uint8_t* aad, size_t aadn, const uint8_t* in,
                   size_t n, uint8_t* out, const uint8_t tag[16]) {
  if (!approved()) return KC_ERR_STATE;
  if (ctx == nullptr || !aeadArgsOk(nonce, aad, aadn, in, n, out, tag)) return KC_ERR_PARAM;
  const bool ok = ctx->aria ? ctx->aria->open(nonce, aad, aadn, in, n, out, tag)
                            : ctx->lea->open(nonce, aad, aadn, in, n, out, tag);
  return ok ? KC_OK : KC_ERR_AUTH;
}

void kc_aead_free(kc_aead_ctx* ctx) {
  delete ctx;  // Gcm 소멸자가 키 스케줄 · GHASH 표를 지운다
}

void kc_secure_zero(void* p, size_t n) { kcrypto::secureZero(p, n); }

kc_rc kc_ecdh_p256_keygen(uint8_t priv[32], uint8_t pub[65]) {
  if (!approved()) return KC_ERR_STATE;
  if (priv == nullptr || pub == nullptr) return KC_ERR_PARAM;
  uint8_t d[32];
  {
    std::lock_guard<std::mutex> lock(g_mu);
    if (!approved()) return KC_ERR_STATE;
    // FIPS 186-4 B.4.2(시험 후보 버리기): [1, n-1] 밖이면 다시 뽑는다(확률 약 2^-32).
    do {
      const kc_rc rc = drbgOutput(d, sizeof(d));
      if (rc != KC_OK) return rc;
    } while (!kcrypto::p256::validPrivateKey(d));
  }
  // 쌍 일치 시험(SP 800-56A 5.6.2.1.4): 공개키를 한 번 더 계산해 같은지, 곡선 위의 점인지 본다.
  uint8_t check[65];
  const bool ok = kcrypto::p256::publicKey(d, pub) && kcrypto::p256::publicKey(d, check) &&
                  std::memcmp(pub, check, sizeof(check)) == 0 && kcrypto::p256::validPublicKey(pub);
  if (!ok) {
    kc_secure_zero(d, sizeof(d));
    kc_secure_zero(pub, 65);
    std::lock_guard<std::mutex> lock(g_mu);
    enterError("조건부 시험 실패: ECDH P-256 키 쌍 일치 시험");
    return KC_ERR_SELFTEST;
  }
  std::memcpy(priv, d, sizeof(d));
  kc_secure_zero(d, sizeof(d));
  return KC_OK;
}

kc_rc kc_ecdh_p256_shared(const uint8_t priv[32], const uint8_t peer_pub[65], uint8_t out[32]) {
  if (!approved()) return KC_ERR_STATE;
  if (priv == nullptr || peer_pub == nullptr || out == nullptr) return KC_ERR_PARAM;
  return kcrypto::p256::sharedSecret(priv, peer_pub, out) ? KC_OK : KC_ERR_PARAM;
}

kc_rc kc_kbkdf_hmac_sha256(const uint8_t* key, size_t keylen, const uint8_t* label, size_t labellen,
                           const uint8_t* context, size_t ctxlen, uint8_t* out, size_t outlen) {
  if (!approved()) return KC_ERR_STATE;
  // L(비트)이 고정 입력의 32비트 칸에 들어가야 한다.
  if (key == nullptr || keylen == 0 || (labellen > 0 && label == nullptr) || (ctxlen > 0 && context == nullptr) ||
      out == nullptr || outlen == 0 || outlen >= (size_t{1} << 29))
    return KC_ERR_PARAM;
  kcrypto::kbkdfHmacSha256(key, keylen, label, labellen, context, ctxlen, out, outlen);
  return KC_OK;
}

kc_rc kc_ecdsa_p256_verify(const uint8_t pub[65], const uint8_t hash[32], const uint8_t sig[64]) {
  if (!approved()) return KC_ERR_STATE;
  // 형식 오류(널 · 공개키 형식 · 범위 · 곡선 밖)는 그 호출만 KC_ERR_PARAM 이고 모듈 상태는 그대로다(PRD R1.2).
  // r · s 가 [1, n-1] 밖인 서명은 FIPS 186-4 6.4.2 대로 "틀린 서명"(KC_ERR_AUTH)으로 본다.
  if (pub == nullptr || hash == nullptr || sig == nullptr || !kcrypto::p256::validPublicKey(pub)) return KC_ERR_PARAM;
  return kcrypto::p256::ecdsaVerify(pub, hash, sig) ? KC_OK : KC_ERR_AUTH;
}

kc_rc kc_aead_encrypt(kc_suite s, const uint8_t* key, const uint8_t nonce[12], const uint8_t* aad, size_t aadn,
                      const uint8_t* in, size_t n, uint8_t* out, uint8_t tag[16]) {
  kc_aead_ctx* ctx = nullptr;
  kc_rc rc = kc_aead_new(s, key, &ctx);
  if (rc != KC_OK) return rc;
  rc = kc_aead_seal(ctx, nonce, aad, aadn, in, n, out, tag);
  kc_aead_free(ctx);
  return rc;
}

kc_rc kc_aead_decrypt(kc_suite s, const uint8_t* key, const uint8_t nonce[12], const uint8_t* aad, size_t aadn,
                      const uint8_t* in, size_t n, uint8_t* out, const uint8_t tag[16]) {
  kc_aead_ctx* ctx = nullptr;
  kc_rc rc = kc_aead_new(s, key, &ctx);
  if (rc != KC_OK) return rc;
  rc = kc_aead_open(ctx, nonce, aad, aadn, in, n, out, tag);
  kc_aead_free(ctx);
  return rc;
}

}  // extern "C"
