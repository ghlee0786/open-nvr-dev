/* kcrypto — KCMVP 대응 암호 모듈의 C API(PRD R1.3 계약).
 * 서버 · 도구는 이 헤더만 부른다 — 검증필 상용 모듈로 바꿀 때 같은 모양의 어댑터로 갈아 끼운다.
 * 모듈 경계는 공유 라이브러리 하나(kcrypto.dll / libkcrypto.so, PRD R17.1)이고 이 헤더의 C 함수만 내보낸다.
 * 모든 함수는 스레드 안전하다. kc_init() 이 APPROVED 를 만들기 전에는 연산 API 가 KC_ERR_STATE 를 돌려준다.
 * 키 길이: ARIA256/LEA256 suite 는 32바이트, ARIA128/LEA128 suite 는 16바이트. */
#ifndef KCRYPTO_KCRYPTO_H
#define KCRYPTO_KCRYPTO_H

#include <stddef.h>
#include <stdint.h>

/* 공개 심볼 표시. 모듈을 빌드할 때는 KCRYPTO_BUILD 가 정의된다(CMake). */
#if defined(_WIN32)
#  if defined(KCRYPTO_BUILD)
#    define KC_API __declspec(dllexport)
#  else
#    define KC_API __declspec(dllimport)
#  endif
#else
#  define KC_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

// include/kcrypto/kcrypto.h
typedef enum { KC_OK=0, KC_ERR_STATE=-1, KC_ERR_PARAM=-2, KC_ERR_AUTH=-3, KC_ERR_SELFTEST=-4, KC_ERR_ENTROPY=-5 } kc_rc;
typedef enum { KC_STATE_POWER_OFF=0, KC_STATE_SELF_TEST=1, KC_STATE_APPROVED=2, KC_STATE_ERROR=3 } kc_state;
typedef enum { KC_SUITE_ARIA256_GCM=1, KC_SUITE_LEA256_GCM=2, KC_SUITE_ARIA128_GCM=3, KC_SUITE_LEA128_GCM=4 } kc_suite;

KC_API kc_rc    kc_init(void);                 /* 자가시험 포함. 성공하면 APPROVED */
KC_API kc_state kc_get_state(void);
KC_API const char* kc_last_error(void);        /* 마지막 실패 사유(사람용) */
KC_API kc_rc kc_selftest(void);                /* 운영 중 수동 재시험(관리 API 에서 호출) */
/* 형상 식별(PRD R17.1): "kcrypto <버전> <빌드 식별자> approved-only <strict 또는 dev>". 상태와 관계없이 부를 수 있다.
 * strict = 무결성 시험 불일치가 ERROR(KC_STRICT_INTEGRITY, Release), dev = 경고만. */
KC_API const char* kc_module_info(void);
/* 자가시험 항목별 결과(PRD R1.2 표의 순서, 무결성 시험이 마지막). 마지막 kc_init · kc_selftest 의 결과이고
 * 상태와 관계없이 부를 수 있다. name 은 모듈 안 상수 문자열(모듈이 올라와 있는 동안 유효)이다. */
typedef struct { const char* name; int result; } kc_selftest_item; /* result: 1 통과 · 0 실패 · -1 아직 안 함 */
/* 항목 수를 돌려주고 items 의 앞 cap 개를 채운다(items == NULL 이면 개수만). */
KC_API size_t kc_selftest_report(kc_selftest_item* items, size_t cap);

KC_API kc_rc kc_random(uint8_t* out, size_t n);                                    /* HMAC_DRBG */
KC_API kc_rc kc_sha256(const uint8_t* m, size_t n, uint8_t out[32]);
KC_API kc_rc kc_hmac_sha256(const uint8_t* k, size_t kn, const uint8_t* m, size_t n, uint8_t out[32]);
KC_API kc_rc kc_pbkdf2_sha256(const uint8_t* pw, size_t pwn, const uint8_t* salt, size_t sn, uint32_t iter, uint8_t* out, size_t outn);

/* AEAD: nonce 12바이트 · tag 16바이트 고정. in == out(제자리) 허용. */
KC_API kc_rc kc_aead_encrypt(kc_suite s, const uint8_t* key, const uint8_t nonce[12],
                      const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out, uint8_t tag[16]);
KC_API kc_rc kc_aead_decrypt(kc_suite s, const uint8_t* key, const uint8_t nonce[12],
                      const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out, const uint8_t tag[16]);
/* 반복 호출용 컨텍스트(키 스케줄 1회) */
typedef struct kc_aead_ctx kc_aead_ctx;
KC_API kc_rc kc_aead_new(kc_suite s, const uint8_t* key, kc_aead_ctx** ctx);
KC_API kc_rc kc_aead_seal(kc_aead_ctx*, const uint8_t nonce[12], const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out, uint8_t tag[16]);
KC_API kc_rc kc_aead_open(kc_aead_ctx*, const uint8_t nonce[12], const uint8_t* aad, size_t aadn, const uint8_t* in, size_t n, uint8_t* out, const uint8_t tag[16]);
KC_API void  kc_aead_free(kc_aead_ctx*);       /* 키 스케줄 제로화 */
KC_API void  kc_secure_zero(void* p, size_t n);

/* 키 설정 · 유도(PRD R17.3, Media 세션 보호). 공개키는 비압축 형식 0x04 || x || y(65바이트),
 * 개인키 · 공유 비밀은 빅 엔디언 32바이트. 호출자는 다 쓴 개인키 · 공유 비밀을 kc_secure_zero 로 지운다. */
/* ECDH P-256(NIST SP 800-56A ECC CDH) 키 쌍 생성: 개인키는 HMAC_DRBG 로 [1, n-1] 에서 뽑고 쌍 일치 시험을 한다. */
KC_API kc_rc kc_ecdh_p256_keygen(uint8_t priv[32], uint8_t pub[65]);
/* 공유 비밀 Z = x(priv · peer_pub). 상대 공개키 검증(형식 · 범위 · 곡선 위)에 실패하면 KC_ERR_PARAM. */
KC_API kc_rc kc_ecdh_p256_shared(const uint8_t priv[32], const uint8_t peer_pub[65], uint8_t out[32]);
/* NIST SP 800-108 카운터 모드 KBKDF(PRF HMAC-SHA256, 카운터 32비트 앞).
 * 고정 입력 = label || 0x00 || context || [outlen × 8]_32(빅 엔디언). 1 ≤ outlen < 2^29. */
KC_API kc_rc kc_kbkdf_hmac_sha256(const uint8_t* key, size_t keylen, const uint8_t* label, size_t labellen,
                                  const uint8_t* context, size_t ctxlen, uint8_t* out, size_t outlen);
/* KBKDF 로 suite 길이의 키를 유도해 바로 AEAD 컨텍스트를 만든다. 유도한 키는 모듈 밖으로 나가지 않는다(R2.2 파일 키). */
KC_API kc_rc kc_aead_new_derived(kc_suite s, const uint8_t* kdk, size_t kdkn, const uint8_t* label, size_t ln,
                                 const uint8_t* context, size_t cn, kc_aead_ctx** ctx);
/* ECDSA P-256 서명 검증(SHA-256 해시를 받는다). pub = 0x04 || x || y(65바이트), sig = r || s(각 32바이트 빅 엔디언).
 * 맞으면 KC_OK, 서명이 틀리면 KC_ERR_AUTH, 형식 오류는 KC_ERR_PARAM(모듈 상태 유지). */
KC_API kc_rc kc_ecdsa_p256_verify(const uint8_t pub[65], const uint8_t hash[32], const uint8_t sig[64]);

#ifdef __cplusplus
}
#endif

#endif /* KCRYPTO_KCRYPTO_H */
