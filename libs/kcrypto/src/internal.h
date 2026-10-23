// kcrypto 모듈 내부 함수(상태기계 · 자가시험 · 엔트로피) — 공개 헤더가 아니다.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <kcrypto/kcrypto.h>

namespace kcrypto::internal {

// 시험 훅 kc_test_inject_failure 로 정한 현재 주입 값(KC_INJECT_*).
int injected();

// 알고리즘별 KAT. 실패하면 false 와 사유.
bool runKats(std::string& why);

// 모듈 파일의 HMAC-SHA256 이 빌드 후 단계가 기록한 "<모듈 파일>.hmac" 과 같은지. 다르면 false 와 사유.
bool integrityMatches(std::string& why);

// 엔트로피 건강 시험 상태를 처음으로 돌리고 시동 시험(1024 표본)을 한다.
kc_rc entropyStartup(std::string& why);
// 운영체제 엔트로피 n 바이트(건강 시험 통과분만). 호출자가 모듈 잠금을 쥐고 있어야 한다.
kc_rc entropyGet(uint8_t* out, size_t n, std::string& why);

}  // namespace kcrypto::internal
