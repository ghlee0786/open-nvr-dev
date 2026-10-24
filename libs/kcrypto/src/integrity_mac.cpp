// 무결성 시험의 측정 함수 — 모듈(kcrypto 공유 라이브러리)과 빌드 후 단계의 kcrypto_integrity_gen 이 함께 쓴다.
#include "integrity_mac.h"

#include <fstream>

#include <kcrypto/detail/bytes.hpp>
#include <kcrypto/detail/hmac.hpp>

namespace kcrypto::internal {

// 검증 기준의 무결성 시험은 "변조 탐지"가 목적이라 키는 비밀이 아니다(공개 고정값, PRD R17.1).
static constexpr char kIntegrityKey[] = "kcrypto-integrity-v2";

bool fileHmacSha256(const std::filesystem::path& file, uint8_t out[32]) {
  std::ifstream f(file, std::ios::binary);
  if (!f) return false;
  Hmac h(reinterpret_cast<const uint8_t*>(kIntegrityKey), sizeof(kIntegrityKey) - 1);
  char buf[64 * 1024];
  while (f) {
    f.read(buf, sizeof(buf));
    const std::streamsize got = f.gcount();
    if (got > 0) h.update(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(got));
  }
  if (f.bad()) return false;
  h.final(out);
  return true;
}

std::string toHex(const uint8_t* p, size_t n) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string s;
  s.reserve(2 * n);
  for (size_t i = 0; i < n; ++i) {
    s += kDigits[p[i] >> 4];
    s += kDigits[p[i] & 15];
  }
  return s;
}

}  // namespace kcrypto::internal
