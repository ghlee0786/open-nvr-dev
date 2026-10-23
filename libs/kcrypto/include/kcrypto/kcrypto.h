/* kcrypto — KCMVP 대응 암호 모듈의 C API(PRD R1.3 계약).
 * 서버 · 도구는 이 헤더만 부른다 — 검증필 상용 모듈로 바꿀 때 같은 모양의 어댑터로 갈아 끼운다.
 * 모든 함수는 스레드 안전하다. kc_init() 이 APPROVED 를 만들기 전에는 연산 API 가 KC_ERR_STATE 를 돌려준다.
 * 키 길이: ARIA256/LEA256 suite 는 32바이트, ARIA128/LEA128 suite 는 16바이트. */
#ifndef KCRYPTO_KCRYPTO_H
#define KCRYPTO_KCRYPTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// include/kcrypto/kcrypto.h
typedef enum { KC_OK=0, KC_ERR_STATE=-1, KC_ERR_PARAM=-2, KC_ERR_AUTH=-3, KC_ERR_SELFTEST=-4, KC_ERR_ENTROPY=-5 } kc_rc;
typedef enum { KC_STATE_POWER_OFF=0, KC_STATE_SELF_TEST=1, KC_STATE_APPROVED=2, KC_STATE_ERROR=3 } kc_state;
typedef enum { KC_SUITE_ARIA256_GCM=1, KC_SUITE_LEA256_GCM=2, KC_SUITE_ARIA128_GCM=3, KC_SUITE_LEA128_GCM=4 } kc_suite;

kc_rc    kc_init(void);                 /* 자가시험 포함. 성공하면 APPROVED */
kc_state kc_get_state(void);
const char* kc_last_error(void);        /* 마지막 실패 사유(사람용) */
kc_rc kc_selftest(void);                /* 운영 중 수동 재시험(관리 API 에서 호출) */

kc_rc kc_random(uint8_t* out, size_t n);                                    /* HMAC_DRBG */
kc_rc kc_sha256(const uint8_t* m, size_t n, uint8_t out[32]);
kc_rc kc_hmac_sha256(const uint8_t* k, size_t kn, const uint8_t* m, size_t n, uint8_t out[32]);
kc_rc kc_pbkdf2_sha256(const uint8_t* pw, size_t pwn, const uint8_t* salt, size_t sn, uint32_t iter, uint8_t* out, size_t outn);

/* AEAD: nonce 12바이트 · tag 16바이트 고정. in == out(제자리) 허용. */
kc_rc kc_aead_encrypt(kc_suite s, const uint8_t* key, const uint8_t nonce[12],
                      const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out, uint8_t tag[16]);
kc_rc kc_aead_decrypt(kc_suite s, const uint8_t* key, const uint8_t nonce[12],
                      const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out, const uint8_t tag[16]);
/* 반복 호출용 컨텍스트(키 스케줄 1회) */
typedef struct kc_aead_ctx kc_aead_ctx;
kc_rc kc_aead_new(kc_suite s, const uint8_t* key, kc_aead_ctx** ctx);
kc_rc kc_aead_seal(kc_aead_ctx*, const uint8_t nonce[12], const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out, uint8_t tag[16]);
kc_rc kc_aead_open(kc_aead_ctx*, const uint8_t nonce[12], const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out, const uint8_t tag[16]);
void  kc_aead_free(kc_aead_ctx*);       /* 키 스케줄 제로화 */
void  kc_secure_zero(void* p, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* KCRYPTO_KCRYPTO_H */
