// 빌드 도구: 무결성 시험 기대값(모듈 상수 표의 HMAC-SHA256)을 계산해 헤더로 쓴다.
//   kcrypto_integrity_gen <출력 헤더>
#include <cstdio>

#include "internal.h"

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "사용법: kcrypto_integrity_gen <출력 헤더>\n");
    return 2;
  }
  uint8_t mac[32];
  kcrypto::internal::integrityMac(mac);
  std::FILE* f = std::fopen(argv[1], "wb");
  if (f == nullptr) {
    std::fprintf(stderr, "열 수 없다: %s\n", argv[1]);
    return 1;
  }
  std::fprintf(f, "// 자동 생성(kcrypto_integrity_gen) — 고치지 않는다.\n#pragma once\n#include <cstdint>\n");
  std::fprintf(f, "namespace kcrypto::internal {\ninline constexpr uint8_t kIntegrityExpected[32] = {");
  for (int i = 0; i < 32; ++i) std::fprintf(f, "%s0x%02x", i ? ", " : "", mac[i]);
  std::fprintf(f, "};\n}  // namespace kcrypto::internal\n");
  return std::fclose(f) == 0 ? 0 : 1;
}
