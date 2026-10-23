# 역할 · 서비스 — kcrypto

보안 수준 1 소프트웨어 모듈이라 모듈 안에서 운영자를 인증하지 않는다. 역할은 호출 맥락으로 나눈다 — 서버의 관리 API(관리자 권한,
PRD R8)가 부르는 서비스는 관리자, 녹화 · 재생 · 세션 코드가 부르는 서비스는 사용자 역할이다. 역할 분리를 모듈 안에서 강제해야
하는지는 **확인 필요**(보안 수준 1 은 역할 인증 요구가 없다고 이해하고 있다).

| 역할 | 서비스 | 함수 | 검증대상 알고리즘 | CSP 접근(생성 G · 읽기 R · 갱신 W · 제로화 Z) |
|---|---|---|---|---|
| 관리자 | 초기화 · 시동 자가시험 | `kc_init` | 전부(KAT) | 운영 DRBG 상태 G · DRBG 시드 G/Z |
| 관리자 | 수동 자가시험 | `kc_selftest` | 전부(KAT) | — (KAT 고정값만) |
| 관리자 | 컨텍스트 생성(키 주입) | `kc_aead_new` | ARIA · LEA · GCM | AEAD 키 R → 키 스케줄 · GHASH 표 G |
| 사용자 | 파일 키 컨텍스트 생성(키 유도 + 주입) | `kc_aead_new_derived` | KBKDF(HMAC-SHA256) · ARIA · LEA · GCM | 키 유도 키(DEK) R · 파일 키 G/Z(모듈 안에서만) → 키 스케줄 · GHASH 표 G |
| 관리자 · 사용자 | 제로화 | `kc_aead_free` · `kc_secure_zero` | — | 키 스케줄 · GHASH 표 Z · 호출자 버퍼 Z |
| 사용자 | 인증 암호화 · 복호화 | `kc_aead_encrypt` · `kc_aead_decrypt` · `kc_aead_seal` · `kc_aead_open` | ARIA/LEA-GCM | AEAD 키 R(일회성 함수는 키 스케줄 G/Z) |
| 사용자 | 해시 | `kc_sha256` | SHA-256 | — |
| 사용자 | 메시지 인증 | `kc_hmac_sha256` | HMAC-SHA256 | HMAC 키 R |
| 사용자 | 비밀번호 기반 키 유도 | `kc_pbkdf2_sha256` | PBKDF2 | 비밀번호 R · 유도 키(KWK) G |
| 사용자 | 난수 생성 | `kc_random` | HMAC_DRBG | 운영 DRBG 상태 R/W |
| 사용자 | ECDH 키 쌍 생성 | `kc_ecdh_p256_keygen` | HMAC_DRBG · ECDH P-256 | 운영 DRBG 상태 R/W · ECDH 개인키 G |
| 사용자 | ECDH 공유 비밀 계산 | `kc_ecdh_p256_shared` | ECDH P-256 | ECDH 개인키 R · 공유 비밀 G |
| 사용자 | 키 기반 키 유도 | `kc_kbkdf_hmac_sha256` | KBKDF(HMAC-SHA256) | 키 유도 키(공유 비밀 등) R · 유도 키(세션 키) G |
| 사용자 | 서명 검증(무결성 매니페스트 · 업데이트 패키지, PRD R21.8) | `kc_ecdsa_p256_verify` | ECDSA P-256 검증 | — (공개키 · 서명만, CSP 없음) |
| 누구나 | 상태 · 형상 · 자가시험 결과 조회 | `kc_get_state` · `kc_last_error` · `kc_module_info` · `kc_selftest_report` | — | — |

## 우회 서비스 · 비검증 서비스

- 우회 서비스(암호화 없이 데이터를 내보내는 경로) 없음.
- 비검증 알고리즘 서비스 없음(`approved-only`).
- `kc_test_inject_failure` 는 시험 훅 모듈 `kcrypto_testhooks` 에만 있는 시험 전용 제어다. 운영 모듈 `kcrypto` 에는 없다.
