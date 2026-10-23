// 엔트로피 소스: Windows BCryptGenRandom · Linux getrandom, 그리고 SP 800-90B 4.4 건강 시험의 간이판.
#include <cstring>

#include <kcrypto/kcrypto_test.h>

#include "internal.h"

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <cerrno>
#include <sys/random.h>
#endif

namespace kcrypto::internal {
namespace {

// 바이트당 최소 엔트로피를 보수적으로 H=4 비트로 보고 거짓 경보 확률 α=2^-20 으로 정한 경계.
constexpr int kRepeatCutoff = 6;  // 반복 횟수 시험: C = 1 + ⌈20/H⌉
constexpr int kAptWindow = 512;   // 적응 비율 시험 창(비이진 표본)
constexpr int kAptCutoff = 62;    // CRITBINOM(512, 2^-4, 1-2^-20) + 1

// 모듈 잠금 아래에서만 바뀐다.
struct Health {
  uint8_t last = 0;
  int run = 0;
  uint8_t aptRef = 0;
  int aptCount = 0;
  int aptPos = 0;
} g_health;

bool healthFeed(const uint8_t* p, size_t n, std::string& why) {
  Health& h = g_health;
  for (size_t i = 0; i < n; ++i) {
    const uint8_t x = p[i];
    if (h.run > 0 && x == h.last) {
      if (++h.run >= kRepeatCutoff) {
        why = "엔트로피 건강 시험 실패(반복 횟수 시험)";
        return false;
      }
    } else {
      h.last = x;
      h.run = 1;
    }
    if (h.aptPos == 0) {
      h.aptRef = x;
      h.aptCount = 1;
    } else if (x == h.aptRef && ++h.aptCount >= kAptCutoff) {
      why = "엔트로피 건강 시험 실패(적응 비율 시험)";
      return false;
    }
    h.aptPos = (h.aptPos + 1) % kAptWindow;
  }
  return true;
}

bool osRandom(uint8_t* out, size_t n) {
  if (injected() == KC_INJECT_ENTROPY) {
    std::memset(out, 0, n);  // 고장 난 소스 흉내 — 건강 시험이 잡아야 한다
    return true;
  }
#ifdef _WIN32
  while (n > 0) {
    const ULONG m = n > 0x10000000 ? 0x10000000 : static_cast<ULONG>(n);
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, out, m, BCRYPT_USE_SYSTEM_PREFERRED_RNG))) return false;
    out += m;
    n -= m;
  }
  return true;
#else
  while (n > 0) {
    const ssize_t r = getrandom(out, n, 0);
    if (r < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    out += r;
    n -= static_cast<size_t>(r);
  }
  return true;
#endif
}

}  // namespace

kc_rc entropyStartup(std::string& why) {
  g_health = Health{};
  uint8_t buf[1024];
  kc_rc rc = KC_OK;
  if (!osRandom(buf, sizeof(buf))) {
    why = "운영체제 엔트로피 소스 호출 실패";
    rc = KC_ERR_ENTROPY;
  } else if (!healthFeed(buf, sizeof(buf), why)) {
    rc = KC_ERR_ENTROPY;
  }
  kc_secure_zero(buf, sizeof(buf));
  return rc;
}

kc_rc entropyGet(uint8_t* out, size_t n, std::string& why) {
  if (!osRandom(out, n)) {
    why = "운영체제 엔트로피 소스 호출 실패";
    kc_secure_zero(out, n);
    return KC_ERR_ENTROPY;
  }
  if (!healthFeed(out, n, why)) {
    kc_secure_zero(out, n);
    return KC_ERR_ENTROPY;
  }
  return KC_OK;
}

}  // namespace kcrypto::internal
