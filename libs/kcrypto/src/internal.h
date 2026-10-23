// kcrypto 모듈 내부 함수(상태기계 · 자가시험 · 엔트로피) — 공개 헤더가 아니다.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <kcrypto/kcrypto.h>
#include <kcrypto/kcrypto_test.h>

namespace kcrypto::internal {

#ifdef NVR_TEST_HOOKS
// 시험 훅 kc_test_inject_failure 로 정한 현재 주입 값(KC_INJECT_*).
int injected();
#else
// 운영 모듈에는 주입 경로가 없다 — 비교가 상수로 접혀 주입 분기가 코드에서 빠진다.
constexpr int injected() { return KC_INJECT_NONE; }
#endif

// 시동 자가시험의 KAT 항목 수(PRD R1.2 표에서 무결성 시험을 뺀 것). 무결성 시험은 module.cpp 가 맨 뒤에 붙인다.
constexpr size_t kKatCount = 13;
// 항목 이름(kc_selftest_report 가 그대로 내보낸다).
extern const char* const kKatNames[kKatCount];

// 알고리즘별 KAT 를 모두 돌려 results[i] 에 1(통과) · 0(실패)을 쓴다. 하나라도 틀리면 false 와
// 틀린 항목 이름을 모은 사유.
bool runKats(int results[kKatCount], std::string& why);

// 모듈 파일의 HMAC-SHA256 이 빌드 후 단계가 기록한 "<모듈 파일>.hmac" 과 같은지. 다르면 false 와 사유.
bool integrityMatches(std::string& why);

// 엔트로피 건강 시험 상태를 처음으로 돌리고 시동 시험(1024 표본)을 한다.
kc_rc entropyStartup(std::string& why);
// 운영체제 엔트로피 n 바이트(건강 시험 통과분만). 호출자가 모듈 잠금을 쥐고 있어야 한다.
kc_rc entropyGet(uint8_t* out, size_t n, std::string& why);

}  // namespace kcrypto::internal
