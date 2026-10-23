# kcrypto 암호 모듈 보안정책 (초안)

> PRD R17.2 의 검증 신청 산출물 초안이다. 지금 인증을 받는 것이 아니라, KCMVP 검증 기준을 만족하도록 만든 모듈을 나중에 신청할 수 있게 정리해 둔다.
> 문서 위치: 원래 자리는 저장소 `docs/kcmvp/` 다. 이 카드(c1)는 `libs/kcrypto/**` 만 쓸 수 있어서 여기에 두었다. 옮길 때는 이 파일을 그대로 `docs/kcmvp/` 로 보낸다.

## 1. 모듈 개요

| 항목 | 내용 |
|---|---|
| 모듈 이름 | kcrypto |
| 형상 식별 | `kc_module_info()` → `"kcrypto <버전> <빌드 식별자> approved-only"` (버전은 `libs/kcrypto/CMakeLists.txt` 의 `_kc_version`, 빌드 식별자는 구성 때의 git 해시 12자리, git 이 없으면 UTC 날짜) |
| 형태 | 소프트웨어 모듈 · 보안 수준 1 |
| 모듈 경계 | 공유 라이브러리 바이너리 하나: Windows `kcrypto.dll`, Linux `libkcrypto.so`. 같은 폴더의 `<모듈 파일>.hmac` 은 무결성 기준값(경계 밖 데이터)이다 |
| 공개 인터페이스 | `include/kcrypto/kcrypto.h` 의 C 함수만 내보낸다(Windows `__declspec(dllexport)`, Linux `visibility=hidden` + 공개 함수만 `default`). 시험 빌드에는 `kc_test_inject_failure`(kcrypto_test.h)도 함께 나간다 — 검증 제출 빌드에서는 빼야 한다(DECISIONS 13) |
| 운영 환경 | Windows 10/11 · Windows Server(x64, MSVC 2022), Linux x86-64(GCC/Clang) — 범용 운영체제의 단일 프로세스 안 |
| 동작 모드 | 검증대상 동작 모드만 둔다(`approved-only`). 비검증 알고리즘(MD5 · SHA-1 · CRC32)은 경계 밖 `libs/nvrcore` 에 있다 |

## 2. 검증대상 알고리즘

| 분류 | 알고리즘 | 표준 | 키 · 매개변수 | 구현 |
|---|---|---|---|---|
| 블록암호 | ARIA-128/192/256 | KS X 1213-1 · RFC 5794 | 16/24/32 B | `src/aria.cpp` |
| 블록암호 | LEA-128/192/256 | TTAK.KO-12.0223 | 16/24/32 B | `src/lea.cpp` |
| 운영 모드 | CTR · GCM | KS X 1213-2 · NIST SP 800-38A/38D | GCM 논스 12 B · 태그 16 B | `include/kcrypto/detail/gcm.hpp`, `src/ghash.cpp` |
| 해시 | SHA-256 | KS X ISO/IEC 10118-3 · FIPS 180-4 | — | `src/sha256.cpp` |
| 메시지 인증 | HMAC-SHA256 | KS X ISO/IEC 9797-2 · RFC 2104 | 임의 길이 키 | `src/hmac.cpp` |
| 난수 발생 | HMAC_DRBG(SHA-256) | NIST SP 800-90A | 보안 강도 256, 예측 내성 없음 | `src/hmac_drbg.cpp`, `src/module.cpp` |
| 키 유도 | PBKDF2-HMAC-SHA256 | RFC 8018 | 반복 ≥ 1(운영 600,000회) | `src/hmac.cpp` |

C API 의 AEAD suite: `KC_SUITE_ARIA256_GCM` · `KC_SUITE_LEA256_GCM`(키 32 B), `KC_SUITE_ARIA128_GCM` · `KC_SUITE_LEA128_GCM`(키 16 B).
ECDH(P-256) · KBKDF 는 PRD R17.3 에 따라 나중에 이 경계 안에 더한다.

## 3. 인터페이스 명세

| 분류 | 함수 · 인자 |
|---|---|
| 데이터 입력 | 평문 · 암호문(`in`), AAD(`aad`), 메시지(`m`), 비밀번호 · 솔트(`pw` · `salt`) |
| 데이터 출력 | 암호문 · 평문(`out`), 태그(`tag`), 해시 · MAC(`out[32]`), 유도 키(`out`), 난수(`kc_random` 의 `out`) |
| 제어 입력 | `kc_init` · `kc_selftest`, suite 선택, 키(`key` · `k`) · 논스(`nonce`), 반복 횟수(`iter`), 컨텍스트 생성 · 해제(`kc_aead_new` · `kc_aead_free`), `kc_secure_zero` |
| 상태 출력 | 반환 코드(`kc_rc`: OK · STATE · PARAM · AUTH · SELFTEST · ENTROPY), `kc_get_state`, `kc_last_error`, `kc_module_info` |

## 4. 동작 상태

```
POWER_OFF ─kc_init()─▶ SELF_TEST ─전부 통과─▶ APPROVED ─조건부 시험 실패 · 수동 자가시험 실패─▶ ERROR
                           └──────실패──────────────────────────────────────────────────────▶ ERROR ─kc_init() 재시도만
```

- APPROVED 가 아니면 모든 암호 연산이 `KC_ERR_STATE` 를 돌려준다. 이미 만든 컨텍스트로 부르는 연산도 같다.
- ERROR 로 들어갈 때 운영 DRBG 상태와 연속 시험 기준 블록을 지운다.
- `kc_last_error` 는 ERROR 로 간 원인을 남긴다. 거부된 호출은 이 값을 덮어쓰지 않는다. 개발 빌드에서 무결성이 틀리면 APPROVED 이면서 경고 문구가 남는다.

## 5. 역할 · 서비스

| 역할 | 서비스 | 함수 | 접근하는 CSP |
|---|---|---|---|
| 관리자 | 초기화 · 시동 자가시험 | `kc_init` | 운영 DRBG 상태(생성) |
| 관리자 | 수동 자가시험 | `kc_selftest` | — (KAT 고정값만) |
| 관리자 | 키 주입(컨텍스트 생성) | `kc_aead_new` | AEAD 키 → 키 스케줄 · GHASH 표 |
| 관리자 | 제로화 | `kc_aead_free` · `kc_secure_zero` | 키 스케줄 · GHASH 표 · 호출자 버퍼 |
| 사용자 | 인증 암호화 · 복호화 | `kc_aead_encrypt/decrypt` · `kc_aead_seal/open` | AEAD 키(사용) |
| 사용자 | 해시 | `kc_sha256` | — |
| 사용자 | MAC | `kc_hmac_sha256` | HMAC 키(사용) |
| 사용자 | 키 유도 | `kc_pbkdf2_sha256` | 비밀번호(입력) · 유도 키(출력) |
| 사용자 | 난수 | `kc_random` | 운영 DRBG 상태(갱신) |
| 누구나 | 상태 · 형상 조회 | `kc_get_state` · `kc_last_error` · `kc_module_info` | — |

보안 수준 1 이라 역할 인증은 없다. 역할 구분은 호출하는 서버 코드(R8 권한)가 맡는다.

## 6. 핵심보안매개변수(CSP)

| CSP | 생성 | 모듈 안 저장 위치 | 사용 | 입출력 | 제로화 |
|---|---|---|---|---|---|
| KWK(패스프레이즈 → PBKDF2) | `kc_pbkdf2_sha256`(호출자) | 호출 동안만(HMAC 상태) | KEK 감싸기 | 출력 → 호출자 | 호출 끝에 내부 U · T · HMAC 패드 상태를 지움. 호출자 사본은 `kc_secure_zero` |
| KEK · DEK | `kc_random`(DRBG) | 컨텍스트의 키 스케줄 · GHASH 표 | AEAD(감싸기 · 레코드 암호화) | 평문 키 입력(`kc_aead_new`) | `kc_aead_free`(Gcm · Aria · Lea · Ghash 소멸자) |
| 세션 키(R17.3) | 키 합의 뒤 KDF(2단계) | 컨텍스트 | Media AEAD | 평문 키 입력 | `kc_aead_free` |
| AEAD 키 사본 | `kcrypto::AeadContext` 생성 | 호출자 객체(경계 밖 헤더 전용 래퍼) | `hmacSha256`(.nvb header_mac) | — | 소멸 · 이동 때 `kc_secure_zero` |
| HMAC 키 · 패드 상태 | 호출자 입력 | 호출 동안 ipad · opad 흡수 상태 | MAC | 입력 | `Hmac` 소멸자(`Hmac::clear`) |
| 운영 DRBG 상태(K · V · 카운터) | `kc_init` 때 OS 엔트로피 48 B 로 인스턴스화 | 모듈 전역(`g_drbg`) | `kc_random` | 출력 없음 | ERROR 진입 · 프로세스 종료(소멸자) |
| DRBG 시드(엔트로피 · 논스) | BCryptGenRandom / getrandom | 지역 버퍼 | 인스턴스화 · 재시드 | 출력 없음 | 사용 직후 지움 |
| 연속 시험 기준 블록 | 직전 DRBG 출력 32 B | 모듈 전역 | 연속 출력 비교 | 출력 없음 | ERROR 진입 |
| 중간값(라운드 상태 · 키스트림 · 카운터 · 기대 태그) | 연산 중 | 지역 버퍼 | — | — | 블록 · 호출 끝에 지움 |

해제 때 비밀이 아닌 기록용 필드(라운드 수 · 길이 · 카운터)도 함께 지워 객체 메모리가 전부 0 이 된다. `tests/test_zeroize.cpp` 가 Aria · Lea · Ghash · Gcm · Sha256 · Hmac · HmacDrbg 의 소멸자와 `clear()` 뒤 메모리 패턴을 확인한다.
한계: 컴파일러가 레지스터나 스택 임시값으로 옮긴 사본(예: SHA-256 압축 함수의 작업 변수)은 지우지 못한다.

## 7. 자가시험

| 구분 | 시험 | 시점 | 실패 시 |
|---|---|---|---|
| 시동 | ARIA-128 · ARIA-256 암복호 KAT(RFC 5794) | `kc_init` · `kc_selftest` | ERROR, `KC_ERR_SELFTEST` |
| 시동 | LEA-128(KCMVP) · LEA-256(TTAK 예제) 암복호 KAT | 같음 | 같음 |
| 시동 | ARIA-256-GCM(RFC 8269) · LEA-128-GCM(KCMVP) 암복호 + 태그 검증 + 변조 태그 거부 | 같음 | 같음 |
| 시동 | SHA-256("abc") · HMAC-SHA256(RFC 4231 TC2) | 같음 | 같음 |
| 시동 | HMAC_DRBG 인스턴스화 · 생성 · 재시드(NIST CAVP 2건) | 같음 | 같음 |
| 시동 | 무결성: 모듈 파일의 HMAC-SHA256 ↔ `<모듈 파일>.hmac`(빌드 후 단계가 기록) | 같음 | `KC_STRICT_INTEGRITY` 빌드는 ERROR, 개발 빌드는 경고(`kc_last_error`, stderr) |
| 시동 | 엔트로피 시동 건강 시험(1024 표본) | `kc_init` | ERROR, `KC_ERR_ENTROPY` |
| 조건부 | DRBG 연속 출력 비교(32 B 블록마다 직전 블록과 비교) | `kc_random` · `kc_init` | ERROR, `KC_ERR_SELFTEST`, 출력 버퍼를 지움 |
| 조건부 | 엔트로피 반복 횟수 시험(경계 6) · 적응 비율 시험(창 512 · 경계 62), SP 800-90B 4.4 간이판 | 엔트로피를 뽑을 때마다(인스턴스화 · 재시드) | ERROR, `KC_ERR_ENTROPY` |

실패 주입 시험 훅: `kc_test_inject_failure(KC_INJECT_SELFTEST_KAT | KC_INJECT_DRBG_REPEAT | KC_INJECT_ENTROPY)`. 시험은 `tests/test_state.cpp` 와 `tests/test_integrity.cpp` 에 있다.

## 8. 시험 벡터 도구

`kcrypto_cavp <요청 파일> <응답 파일>` 은 ARIA · LEA 의 ECB · CTR · GCM, SHA-256, HMAC-SHA256, HMAC_DRBG 를 지원한다. 형식은 `tools/kcrypto_cavp.cpp` 머리 주석에 있고, 견본은 `tests/cavp/sample.req` → `sample.rsp`(ctest `kcrypto_cavp_sample`)이다. NCSC 배포 형식이 확정되면 이 도구의 파서를 그 형식에 맞춘다.

## 9. 설계 · 소스 대응표

| 요구 | 소스 · 함수 |
|---|---|
| 모듈 경계 · 공개 심볼 | `CMakeLists.txt`(`kcrypto` SHARED, `kcrypto_algo` OBJECT, visibility hidden) · `kcrypto.h` 의 `KC_API` |
| 상태기계 · 서비스 | `src/module.cpp`: `kc_init` · `kc_selftest` · `enterError` · 각 `kc_*` |
| 시동 KAT | `src/selftest.cpp`: `runKats` |
| 무결성 | `src/integrity.cpp`: `integrityMatches` · `modulePath`, `src/integrity_mac.cpp`: `fileHmacSha256`, `src/integrity_gen.cpp`(빌드 후 단계) |
| 엔트로피 · 건강 시험 | `src/entropy.cpp`: `osRandom` · `healthFeed` · `entropyStartup` · `entropyGet` |
| DRBG 연속 시험 · 재시드 | `src/module.cpp`: `continuousOk` · `drbgOutput` · `seedDrbg` |
| 제로화 | `src/secure_zero.cpp`: `kcrypto::secureZero`(volatile) · 각 클래스의 `clear()` · `kc_aead_free` |
| 형상 식별 | `src/module.cpp`: `kc_module_info` |
