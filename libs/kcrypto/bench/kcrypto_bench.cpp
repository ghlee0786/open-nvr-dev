// kcrypto_bench — ARIA-256-GCM · LEA-256-GCM · SHA-256 처리량(MB/s, 한 코어)을 잰다(PRD R1.4).
//   kcrypto_bench [--quick]   (--quick: 알고리즘마다 약 0.25초, 전체 1~2초)
// 성능 목표(ARIA-256-GCM ≥ 150 · LEA-256-GCM ≥ 300 MB/s)에 못 미쳐도 실패로 보지 않고 표시만 한다.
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
  kc_secure_zero(key, sizeof(key));
  return 0;
}
