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

// 모듈 상수 표(tables.cpp)의 HMAC-SHA256. 빌드 때 kcrypto_integrity_gen 이 같은 함수로 기대값을 기록한다.
void integrityMac(uint8_t out[32]);
// integrityMac 이 빌드 때 기록한 값과 같은지.
bool integrityMatches();

// 엔트로피 건강 시험 상태를 처음으로 돌리고 시동 시험(1024 표본)을 한다.
kc_rc entropyStartup(std::string& why);
// 운영체제 엔트로피 n 바이트(건강 시험 통과분만). 호출자가 모듈 잠금을 쥐고 있어야 한다.
kc_rc entropyGet(uint8_t* out, size_t n, std::string& why);

}  // namespace kcrypto::internal
