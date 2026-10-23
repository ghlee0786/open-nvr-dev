/* kcrypto 시험 훅 — 자가시험 · 조건부 시험 실패를 일부러 일으켜 상태기계를 시험한다.
 * 시험 코드만 부른다. 주입은 해제(KC_INJECT_NONE)할 때까지 유지된다.
 * 함수는 NVR_TEST_HOOKS 로 빌드한 별도 모듈 kcrypto_testhooks 에만 있다 — 운영 kcrypto 에는 심볼이 없다(PRD R17.1).
 * 상수(KC_INJECT_*)는 모듈 소스가 훅 없는 빌드에서도 같은 이름으로 비교하도록 늘 보인다. */
#ifndef KCRYPTO_KCRYPTO_TEST_H
#define KCRYPTO_KCRYPTO_TEST_H

#include <kcrypto/kcrypto.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  KC_INJECT_NONE = 0,
  KC_INJECT_SELFTEST_KAT = 1, /* 시동 · 수동 자가시험의 KAT 비교가 틀리게 */
  KC_INJECT_DRBG_REPEAT = 2,  /* DRBG 연속 출력 시험이 같은 블록 반복을 보게 */
  KC_INJECT_ENTROPY = 3       /* 엔트로피 소스가 고정값을 내 건강 시험이 실패하게 */
};

#ifdef NVR_TEST_HOOKS
KC_API void kc_test_inject_failure(int what);
#endif

#ifdef __cplusplus
}
#endif

#endif /* KCRYPTO_KCRYPTO_TEST_H */
