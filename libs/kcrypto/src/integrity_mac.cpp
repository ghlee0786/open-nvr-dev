// 무결성 시험의 측정 함수 — 라이브러리와 빌드 때 기대값을 만드는 kcrypto_integrity_gen 이 함께 쓴다.
// kcrypto 는 정적 라이브러리라 "모듈 바이너리"가 실행 파일마다 다르므로, 모듈이 들고 다니는 상수 표
// (S-box · 라운드 표 · 상수)를 측정 대상으로 삼는다 — 표가 메모리 · 바이너리에서 바뀌면 값이 달라진다.
#include <kcrypto/detail/hmac.hpp>
#include <kcrypto/kcrypto.h>

#include "internal.h"
#include "tables.h"

namespace kcrypto::internal {

void integrityMac(uint8_t out[32]) {
  static constexpr char kKey[] = "kcrypto-integrity-v1";
  Hmac h(reinterpret_cast<const uint8_t*>(kKey), sizeof(kKey) - 1);
  uint8_t buf[256];
  for (const auto& r : tables::kIntegrityRegions) {
    // volatile 로 읽어 컴파일러가 상수 표의 계산을 빌드 때 접어 버리지 못하게 한다.
    const volatile uint8_t* p = static_cast<const volatile uint8_t*>(r.p);
    for (size_t off = 0; off < r.n;) {
      const size_t m = r.n - off < sizeof(buf) ? r.n - off : sizeof(buf);
      for (size_t i = 0; i < m; ++i) buf[i] = p[off + i];
      h.update(buf, m);
      off += m;
    }
  }
  h.final(out);
  kc_secure_zero(buf, sizeof(buf));
}

}  // namespace kcrypto::internal
