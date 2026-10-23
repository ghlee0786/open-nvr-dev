// kcrypto_bench — 저장 suite(ARIA-256-GCM · LEA-256-GCM)의 처리량(MB/s · KB당 µs, 한 코어)과 프레임 하나를 봉인하는
// 시간(평균 프레임 16 KB 의 p50 · IDR 200 KB 의 p99), SHA-256 처리량, ECDH P-256 · KBKDF 한 번의 시간을 잰다(PRD R1.4).
// 첫 줄에 CPU 모델 · 클럭 · 구현 경로(ARIA 표 · GHASH 8비트 표 또는 PCLMULQDQ)를 쓴다.
//   kcrypto_bench [--quick] [--check]
//     --quick: 항목마다 약 0.25초(ctest 용)
//     --check: R1.4 합격선(ARIA-256-GCM ≥ 100 MB/s · LEA-256-GCM ≥ 200 MB/s · 16 KB p50 ≤ 0.2 ms · 200 KB p99 ≤ 2.5 ms)
//              미달이면 종료 코드 1. 기준 CPU 에서만 쓴다 — 개발 PC 의 ctest 는 --quick 으로 출력만 남긴다.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include <kcrypto/detail/gcm.hpp>
#include <kcrypto/kcrypto.h>

#ifdef _WIN32
#include <intrin.h>
#include <windows.h>
#include <winreg.h>
#else
#include <cpuid.h>
#include <fstream>
#endif

namespace {

using Clock = std::chrono::steady_clock;

double measure(double seconds, size_t bytesPerCall, const std::function<bool()>& fn) {
  const auto start = Clock::now();
  size_t calls = 0;
  double elapsed = 0;
  do {
    for (int i = 0; i < 8; ++i) {
      if (!fn()) return -1;
      ++calls;
    }
    elapsed = std::chrono::duration<double>(Clock::now() - start).count();
  } while (elapsed < seconds);
  return static_cast<double>(calls) * static_cast<double>(bytesPerCall) / elapsed / 1e6;
}

// 한 번 호출의 평균 시간(밀리초).
double perCallMs(double seconds, const std::function<bool()>& fn) {
  const double callsPerUs = measure(seconds, 1, fn);
  return callsPerUs <= 0 ? -1 : 1e-3 / callsPerUs;
}

// 호출마다 시간을 재 백분위수(밀리초)를 낸다. 최소 minSamples 번, seconds 가 지날 때까지.
bool percentilesMs(double seconds, size_t minSamples, const std::function<bool()>& fn, double& p50, double& p99) {
  std::vector<double> ms;
  const auto start = Clock::now();
  while (ms.size() < minSamples || std::chrono::duration<double>(Clock::now() - start).count() < seconds) {
    const auto t0 = Clock::now();
    if (!fn()) return false;
    ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
  }
  std::sort(ms.begin(), ms.end());
  auto at = [&](double q) { return ms[std::min(ms.size() - 1, static_cast<size_t>(q * static_cast<double>(ms.size())))]; };
  p50 = at(0.50);
  p99 = at(0.99);
  return true;
}

std::string cpuModel() {
  unsigned int r[12] = {};
#ifdef _WIN32
  int regs[4];
  __cpuid(regs, static_cast<int>(0x80000000));
  if (static_cast<unsigned int>(regs[0]) < 0x80000004) return "알 수 없는 CPU";
  for (int i = 0; i < 3; ++i) __cpuid(reinterpret_cast<int*>(r + 4 * i), static_cast<int>(0x80000002 + i));
#else
  if (__get_cpuid_max(0x80000000, nullptr) < 0x80000004) return "알 수 없는 CPU";
  for (unsigned int i = 0; i < 3; ++i) __get_cpuid(0x80000002 + i, &r[4 * i], &r[4 * i + 1], &r[4 * i + 2], &r[4 * i + 3]);
#endif
  std::string s(reinterpret_cast<const char*>(r), sizeof(r));
  s = s.substr(0, s.find('\0'));
  s.erase(0, s.find_first_not_of(' '));
  return s;
}

// 운영체제가 아는 기준 클럭(MHz). 모르면 0.
unsigned long cpuMhz() {
#ifdef _WIN32
  DWORD mhz = 0, size = sizeof(mhz);
  if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "~MHz", RRF_RT_REG_DWORD,
                   nullptr, &mhz, &size) != ERROR_SUCCESS)
    return 0;
  return mhz;
#else
  std::ifstream f("/proc/cpuinfo");
  std::string line;
  while (std::getline(f, line)) {
    if (line.rfind("cpu MHz", 0) == 0) {
      const size_t colon = line.find(':');
      if (colon != std::string::npos) return static_cast<unsigned long>(std::stod(line.substr(colon + 1)));
    }
  }
  return 0;
#endif
}

}  // namespace

int main(int argc, char** argv) {
  bool quick = false, check = false;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--quick") == 0) {
      quick = true;
    } else if (std::strcmp(argv[i], "--check") == 0) {
      check = true;
    } else {
      std::fprintf(stderr, "사용법: kcrypto_bench [--quick] [--check]\n");
      return 2;
    }
  }
  const double seconds = quick ? 0.25 : 2.0;

  std::printf("CPU: %s · 클럭 %lu MHz · 구현: ARIA 표 · LEA 32비트 · GHASH %s\n", cpuModel().c_str(), cpuMhz(),
              kcrypto::ghashCpuHasPclmul() ? "PCLMULQDQ" : "8비트 표");

  if (kc_init() != KC_OK) {
    std::fprintf(stderr, "kc_init 실패: %s\n", kc_last_error());
    return 1;
  }
  std::printf("%s%s%s\n", kc_module_info(), quick ? " · --quick" : "", check ? " · --check" : "");

  constexpr size_t kBuf = 64 * 1024;  // 처리량 측정 단위
  std::vector<uint8_t> buf(kBuf), out(kBuf);
  uint8_t key[32], nonce[12], tag[16], digest[32];
  if (kc_random(key, sizeof(key)) != KC_OK || kc_random(nonce, sizeof(nonce)) != KC_OK ||
      kc_random(buf.data(), buf.size()) != KC_OK) {
    std::fprintf(stderr, "kc_random 실패: %s\n", kc_last_error());
    return 1;
  }

  bool pass = true;
  auto mark = [&](bool ok) {
    pass = pass && ok;
    return ok ? "" : " — 미달";
  };

  // R1.4 합격선. 프레임 크기는 1080p 4 Mbps 의 평균 P-frame(16 KB)과 IDR(200 KB).
  struct Case {
    const char* name;
    kc_suite suite;
    double minMbps;
  };
  const Case cases[] = {{"ARIA-256-GCM", KC_SUITE_ARIA256_GCM, 100}, {"LEA-256-GCM", KC_SUITE_LEA256_GCM, 200}};
  constexpr size_t kAvgFrame = 16 * 1024, kIdrFrame = 200 * 1024;
  constexpr double kAvgP50Ms = 0.2, kIdrP99Ms = 2.5;
  std::vector<uint8_t> frame(kIdrFrame), sealed(kIdrFrame);
  if (kc_random(frame.data(), frame.size()) != KC_OK) return 1;

  for (const Case& c : cases) {
    kc_aead_ctx* ctx = nullptr;
    if (kc_aead_new(c.suite, key, &ctx) != KC_OK) {
      std::fprintf(stderr, "kc_aead_new 실패\n");
      return 1;
    }
    const double mbps = measure(seconds, kBuf, [&] {
      return kc_aead_seal(ctx, nonce, nonce, sizeof(nonce), buf.data(), buf.size(), out.data(), tag) == KC_OK;
    });
    double avgP50 = 0, avgP99 = 0, idrP50 = 0, idrP99 = 0;
    const bool ok =
        mbps > 0 &&
        percentilesMs(seconds, 200, [&] {
          return kc_aead_seal(ctx, nonce, nonce, sizeof(nonce), frame.data(), kAvgFrame, sealed.data(), tag) == KC_OK;
        }, avgP50, avgP99) &&
        percentilesMs(seconds, 200, [&] {
          return kc_aead_seal(ctx, nonce, nonce, sizeof(nonce), frame.data(), kIdrFrame, sealed.data(), tag) == KC_OK;
        }, idrP50, idrP99);
    kc_aead_free(ctx);
    if (!ok) return 1;
    std::printf("%-13s %8.1f MB/s  %6.2f µs/KB  (합격선 %.0f MB/s%s)\n", c.name, mbps, 1024.0 / mbps, c.minMbps,
                mark(mbps >= c.minMbps));
    std::printf("%-13s  16 KB 프레임 p50 %7.3f ms · p99 %7.3f ms  (합격선 p50 ≤ %.1f ms%s)\n", c.name, avgP50, avgP99,
                kAvgP50Ms, mark(avgP50 <= kAvgP50Ms));
    std::printf("%-13s 200 KB 프레임 p50 %7.3f ms · p99 %7.3f ms  (합격선 p99 ≤ %.1f ms%s)\n", c.name, idrP50, idrP99,
                kIdrP99Ms, mark(idrP99 <= kIdrP99Ms));
  }
  const double sha = measure(seconds, kBuf, [&] { return kc_sha256(buf.data(), buf.size(), digest) == KC_OK; });
  if (sha < 0) return 1;
  std::printf("%-13s %8.1f MB/s  %6.2f µs/KB\n", "SHA-256", sha, 1024.0 / sha);

  // 키 설정 · 유도는 세션 · 파일마다 한 번.
  uint8_t priv[32], pub[65], peerPriv[32], peerPub[65], z[32], derived[32];
  if (kc_ecdh_p256_keygen(peerPriv, peerPub) != KC_OK) {
    std::fprintf(stderr, "kc_ecdh_p256_keygen 실패: %s\n", kc_last_error());
    return 1;
  }
  const double keygenMs = perCallMs(seconds, [&] { return kc_ecdh_p256_keygen(priv, pub) == KC_OK; });
  const double sharedMs = perCallMs(seconds, [&] { return kc_ecdh_p256_shared(priv, peerPub, z) == KC_OK; });
  static const uint8_t kLabel[] = "nvr-rec-file/2", kContext[] = "file-context";
  const double kbkdfMs = perCallMs(seconds, [&] {
    return kc_kbkdf_hmac_sha256(z, sizeof(z), kLabel, sizeof(kLabel) - 1, kContext, sizeof(kContext) - 1, derived,
                                sizeof(derived)) == KC_OK;
  });
  if (keygenMs < 0 || sharedMs < 0 || kbkdfMs < 0) return 1;
  std::printf("%-21s %8.3f ms  (쌍 일치 시험 포함)\n", "ECDH P-256 키 생성", keygenMs);
  std::printf("%-21s %8.3f ms\n", "ECDH P-256 공유 비밀", sharedMs);
  std::printf("%-21s %8.3f ms\n", "KBKDF 32B", kbkdfMs);

  kc_secure_zero(priv, sizeof(priv));
  kc_secure_zero(peerPriv, sizeof(peerPriv));
  kc_secure_zero(z, sizeof(z));
  kc_secure_zero(derived, sizeof(derived));
  kc_secure_zero(key, sizeof(key));
  if (!pass) std::printf("합격선 미달 항목이 있다%s\n", check ? "(--check: 실패)" : "(실패로 보지 않음 — --check 로 판정)");
  return check && !pass ? 1 : 0;
}
