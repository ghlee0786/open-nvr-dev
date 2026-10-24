// kcrypto_bench — ARIA-256-GCM · LEA-256-GCM · SHA-256 처리량(MB/s, 한 코어)을 잰다(PRD R1.4).
// R17.3: ECDH P-256 · KBKDF 한 번의 시간과 1080p 30fps 프레임(P-frame 약 16 KB · I-frame 150 KB) 하나를
// LEA-128-GCM · ARIA-128-GCM 으로 봉인하는 시간(목표 프레임당 < 0.2 ms)도 잰다.
//   kcrypto_bench [--quick]   (--quick: 항목마다 약 0.25초, 전체 3~4초)
// 성능 목표(ARIA-256-GCM ≥ 150 · LEA-256-GCM ≥ 300 MB/s · 프레임당 < 0.2 ms)에 못 미쳐도 실패로 보지 않고 표시만 한다.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

#include <kcrypto/detail/gcm.hpp>
#include <kcrypto/kcrypto.h>

namespace {

double measure(double seconds, size_t bytesPerCall, const std::function<bool()>& fn) {
  using clock = std::chrono::steady_clock;
  const auto start = clock::now();
  size_t calls = 0;
  double elapsed = 0;
  do {
    for (int i = 0; i < 8; ++i) {
      if (!fn()) return -1;
      ++calls;
    }
    elapsed = std::chrono::duration<double>(clock::now() - start).count();
  } while (elapsed < seconds);
  return static_cast<double>(calls) * static_cast<double>(bytesPerCall) / elapsed / 1e6;
}

// 한 번 호출의 평균 시간(밀리초).
double perCallMs(double seconds, const std::function<bool()>& fn) {
  const double callsPerUs = measure(seconds, 1, fn);
  return callsPerUs <= 0 ? -1 : 1e-3 / callsPerUs;
}

}  // namespace

int main(int argc, char** argv) {
  const bool quick = argc > 1 && std::strcmp(argv[1], "--quick") == 0;
  const double seconds = quick ? 0.25 : 2.0;

  if (kc_init() != KC_OK) {
    std::fprintf(stderr, "kc_init 실패: %s\n", kc_last_error());
    return 1;
  }

  constexpr size_t kBuf = 64 * 1024;  // 프레임 레코드 하나 크기 정도
  std::vector<uint8_t> buf(kBuf), out(kBuf);
  uint8_t key[32], nonce[12], tag[16], digest[32];
  if (kc_random(key, sizeof(key)) != KC_OK || kc_random(nonce, sizeof(nonce)) != KC_OK ||
      kc_random(buf.data(), buf.size()) != KC_OK) {
    std::fprintf(stderr, "kc_random 실패: %s\n", kc_last_error());
    return 1;
  }

  std::printf("kcrypto_bench%s: 버퍼 %zu KiB, GHASH %s\n", quick ? " --quick" : "", kBuf / 1024,
              kcrypto::ghashCpuHasPclmul() ? "PCLMULQDQ 가속" : "8비트 표");

  struct Case {
    const char* name;
    kc_suite suite;
    double target;
  };
  const Case cases[] = {{"ARIA-256-GCM", KC_SUITE_ARIA256_GCM, 150}, {"LEA-256-GCM", KC_SUITE_LEA256_GCM, 300}};
  for (const Case& c : cases) {
    kc_aead_ctx* ctx = nullptr;
    if (kc_aead_new(c.suite, key, &ctx) != KC_OK) {
      std::fprintf(stderr, "kc_aead_new 실패\n");
      return 1;
    }
    const double mbps = measure(seconds, kBuf, [&] {
      return kc_aead_seal(ctx, nonce, nonce, sizeof(nonce), buf.data(), buf.size(), out.data(), tag) == KC_OK;
    });
    kc_aead_free(ctx);
    if (mbps < 0) return 1;
    std::printf("%-13s %8.1f MB/s  (목표 %.0f MB/s%s)\n", c.name, mbps, c.target, mbps >= c.target ? "" : " — 미달");
  }
  const double sha = measure(seconds, kBuf, [&] { return kc_sha256(buf.data(), buf.size(), digest) == KC_OK; });
  if (sha < 0) return 1;
  std::printf("%-13s %8.1f MB/s\n", "SHA-256", sha);

  // R17.3 Media 세션 보호: 키 설정 · 유도는 세션마다 한 번, 봉인은 프레임마다.
  uint8_t priv[32], pub[65], peerPriv[32], peerPub[65], z[32], sessionKey[32];
  if (kc_ecdh_p256_keygen(peerPriv, peerPub) != KC_OK) {
    std::fprintf(stderr, "kc_ecdh_p256_keygen 실패: %s\n", kc_last_error());
    return 1;
  }
  const double keygenMs = perCallMs(seconds, [&] { return kc_ecdh_p256_keygen(priv, pub) == KC_OK; });
  const double sharedMs = perCallMs(seconds, [&] { return kc_ecdh_p256_shared(priv, peerPub, z) == KC_OK; });
  static const uint8_t kLabel[] = "nvr-media", kContext[] = "session";
  const double kbkdfMs = perCallMs(seconds, [&] {
    return kc_kbkdf_hmac_sha256(z, sizeof(z), kLabel, sizeof(kLabel) - 1, kContext, sizeof(kContext) - 1, sessionKey,
                                sizeof(sessionKey)) == KC_OK;
  });
  if (keygenMs < 0 || sharedMs < 0 || kbkdfMs < 0) return 1;
  std::printf("%-21s %8.3f ms  (쌍 일치 시험 포함)\n", "ECDH P-256 키 생성", keygenMs);
  std::printf("%-21s %8.3f ms\n", "ECDH P-256 공유 비밀", sharedMs);
  std::printf("%-21s %8.3f ms\n", "KBKDF 32B", kbkdfMs);

  struct FrameCase {
    const char* name;
    kc_suite suite;
  };
  const FrameCase frameSuites[] = {{"LEA-128-GCM", KC_SUITE_LEA128_GCM}, {"ARIA-128-GCM", KC_SUITE_ARIA128_GCM}};
  const size_t frameSizes[] = {16 * 1024, 150 * 1024};  // 1080p 30fps 의 P-frame · I-frame 크기 정도
  constexpr double kFrameTargetMs = 0.2;
  std::vector<uint8_t> frame(frameSizes[1]), sealed(frameSizes[1]);
  if (kc_random(frame.data(), frame.size()) != KC_OK) return 1;
  for (const FrameCase& c : frameSuites) {
    kc_aead_ctx* ctx = nullptr;
    if (kc_aead_new(c.suite, sessionKey, &ctx) != KC_OK) return 1;
    for (const size_t size : frameSizes) {
      const double ms = perCallMs(seconds, [&] {
        return kc_aead_seal(ctx, nonce, nonce, sizeof(nonce), frame.data(), size, sealed.data(), tag) == KC_OK;
      });
      if (ms < 0) {
        kc_aead_free(ctx);
        return 1;
      }
      std::printf("%-13s %3zu KB 프레임 %8.3f ms  (목표 < %.1f ms%s)\n", c.name, size / 1024, ms, kFrameTargetMs,
                  ms < kFrameTargetMs ? "" : " — 미달");
    }
    kc_aead_free(ctx);
  }
  kc_secure_zero(priv, sizeof(priv));
  kc_secure_zero(peerPriv, sizeof(peerPriv));
  kc_secure_zero(z, sizeof(z));
  kc_secure_zero(sessionKey, sizeof(sessionKey));
  kc_secure_zero(key, sizeof(key));
  return 0;
}
