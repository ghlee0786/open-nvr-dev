// 빌드 후 단계 도구: 모듈 바이너리의 HMAC-SHA256 을 16진수로 기록한다(PRD R17.1).
//   kcrypto_integrity_gen <kcrypto.dll | libkcrypto.so> <출력: 같은 이름 + .hmac>
#include <cstdio>
#include <fstream>

#include "integrity_mac.h"

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "사용법: kcrypto_integrity_gen <모듈 바이너리> <출력 .hmac>\n");
    return 2;
  }
  uint8_t mac[32];
  if (!kcrypto::internal::fileHmacSha256(argv[1], mac)) {
    std::fprintf(stderr, "읽을 수 없다: %s\n", argv[1]);
    return 1;
  }
  std::ofstream f(argv[2], std::ios::binary | std::ios::trunc);
  f << kcrypto::internal::toHex(mac, sizeof(mac)) << '\n';
  return f.good() ? 0 : 1;
}
