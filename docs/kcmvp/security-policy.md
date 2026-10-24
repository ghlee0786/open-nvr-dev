# kcrypto 암호 모듈 보안정책 (초안)

> PRD R17 의 검증 신청 산출물 초안이다. 이전 작업이 `libs/kcrypto/docs/kcmvp/security-policy.md` 에 둔 초안을 이 자리로 옮기고
> ECDH P-256 · KBKDF 를 더했다. 카드 K1 · K2 에서 시험 훅 분리(`kcrypto_testhooks`) · Release STRICT · 형상 문자열의 strict/dev ·
> 파일 키 컨텍스트(`kc_aead_new_derived`) · 자가시험 항목별 결과(`kc_selftest_report`)를, 카드 K3 에서 ECDSA P-256 서명 검증
> (`kc_ecdsa_p256_verify`, 자가시험 14번 — 모두 15항목) · 형상 문자열의 제품 버전을 반영했다. 인터페이스 · 역할 · CSP · 자가시험 ·
> 대응표는 같은 폴더의 다른 문서로 나눴다.

## 1. 모듈 개요

| 항목 | 내용 |
|---|---|
| 모듈 이름 | kcrypto |
| 형상 식별 | `kc_module_info()` → `"kcrypto <버전> <빌드 식별자> approved-only <strict 또는 dev>"`(README 의 "형상"). `strict` = 무결성 불일치가 ERROR 인 빌드 |
| 형태 | 소프트웨어 암호 모듈(범용 운영체제 위의 공유 라이브러리) |
| 보안 수준 | 1 — 물리적 보안 · 역할 인증 요구 없음. 역할 구분은 호출하는 서버(PRD R8 권한)가 한다 |
| 모듈 경계 | 공유 라이브러리 바이너리 하나: Windows `kcrypto.dll`, Linux `libkcrypto.so`. 모듈을 쓰는 실행 파일 · 운영체제 · 하드웨어는 경계 밖이다. 같은 폴더의 `<모듈 파일>.hmac`(무결성 기준값)은 경계 밖 데이터다 |
| 공개 인터페이스 | `include/kcrypto/kcrypto.h` 의 C 함수 22개만 내보낸다(Windows `__declspec(dllexport)`, Linux `visibility=hidden` + 공개 함수만 `default`). ctest `kcrypto_module_exports` 가 `dumpbin /exports`(Linux `nm -D`) 목록 = 헤더의 `KC_API` 함수 목록이고 시험 훅 이름이 바이너리에 없음을 확인한다 |
| 시험 훅 모듈 | 실패 주입 훅 `kc_test_inject_failure`(`kcrypto_test.h`)는 같은 소스를 `NVR_TEST_HOOKS` 로 빌드한 **다른 이름의 DLL** `kcrypto_testhooks` 에만 있다. 상태기계 시험(`kcrypto_state_test`)만 이것을 링크하고, 서버 · 도구는 운영 `kcrypto` 만 쓴다. release 프리셋은 `NVR_TEST_HOOKS=OFF` 라 이 DLL 을 만들지 않는다 |
| 헤더 전용 래퍼 | `kcrypto::AeadContext`(`aead_context.hpp`)와 `kcrypto::SecretBytes`(`secret_bytes.hpp`)는 C API 만 부르는 호출자 쪽 코드로, 경계 밖이다. `AeadContext` 는 원 키 사본을 들지 않는다(포인터 · suite 뿐). `SecretBytes` 는 모듈 밖에서 평문 키(DEK · KEK 등)를 드는 잠금 메모리(`VirtualLock`/`mlock`) · 이동 전용 · 소멸 때 `kc_secure_zero` 버퍼다 |

### 1.1 경계 안의 구성 요소

| 구성 요소 | 소스 |
|---|---|
| 알고리즘(내보내지 않는 C++ 코드, OBJECT 라이브러리 `kcrypto_algo`) | `src/aria.cpp` · `src/lea.cpp` · `src/ghash.cpp` · `include/kcrypto/detail/gcm.hpp` · `src/sha256.cpp` · `src/hmac.cpp` · `src/hmac_drbg.cpp` · `src/p256.cpp` · `src/ecdsa_verify.cpp` · `src/tables.cpp` · `src/secure_zero.cpp` · `src/integrity_mac.cpp` |
| 모듈 관리(상태기계 · C API · 자가시험 · 엔트로피 · 무결성) | `src/module.cpp` · `src/selftest.cpp` · `src/entropy.cpp` · `src/integrity.cpp` |

경계 밖 도구: `kcrypto_integrity_gen`(빌드 후 단계에서 `.hmac` 기록), `kcrypto_cavp`(시험 벡터 응답), `kcrypto_bench`(성능 측정).
`kcrypto_cavp` · 알고리즘 시험은 같은 소스 · 같은 목적 파일(`kcrypto_algo`)을 직접 링크한다 — 원시 블록 연산 · 외부 엔트로피 DRBG 는
공개 인터페이스에 없기 때문이다. 검증 기관이 모듈 바이너리 자체로 벡터 시험을 요구하면 시험 전용 진입점이 필요하다(**확인 필요**).

## 2. 검증대상 알고리즘

| 분류 | 알고리즘 | 표준 | 키 · 매개변수 | 공개 서비스 |
|---|---|---|---|---|
| 블록암호 | ARIA-128/192/256 | KS X 1213-1 · RFC 5794 | 16/24/32 B | AEAD suite 경유 |
| 블록암호 | LEA-128/192/256 | TTAK.KO-12.0223 | 16/24/32 B | AEAD suite 경유 |
| 운영 모드 | CTR · GCM | KS X 1213-2 · NIST SP 800-38A · 38D | GCM 논스 12 B · 태그 16 B | `kc_aead_*` |
| 해시 | SHA-256 | KS X ISO/IEC 10118-3 · FIPS 180-4 | — | `kc_sha256` |
| 메시지 인증 | HMAC-SHA256 | KS X ISO/IEC 9797-2 · RFC 2104 | 임의 길이 키 | `kc_hmac_sha256` |
| 난수 발생 | HMAC_DRBG(SHA-256) | NIST SP 800-90A Rev.1 | 보안 강도 256, 예측 내성 없음 | `kc_random` |
| 키 유도(비밀번호) | PBKDF2-HMAC-SHA256 | RFC 8018 · NIST SP 800-132 | 반복 ≥ 1(운영 600,000회) | `kc_pbkdf2_sha256` |
| 키 설정 | ECDH P-256(ECC CDH 원시 연산) | NIST SP 800-56A Rev.3 · 곡선 FIPS 186-4 D.1.2.3 | 개인키 32 B, 공개키 비압축 65 B | `kc_ecdh_p256_keygen` · `kc_ecdh_p256_shared` |
| 전자서명 검증 | ECDSA P-256 + SHA-256(검증만 — 서명 생성 없음) | FIPS 186-4 6.4 · 곡선 D.1.2.3 | 공개키 비압축 65 B, 서명 r ‖ s 64 B, 해시 32 B | `kc_ecdsa_p256_verify` |
| 키 유도(키 기반) | KBKDF 카운터 모드, PRF HMAC-SHA256 | NIST SP 800-108 Rev.1 | 카운터 32비트(고정 입력 앞), L 32비트 | `kc_kbkdf_hmac_sha256` · `kc_aead_new_derived`(유도한 키로 바로 AEAD 컨텍스트 — 키는 모듈 밖으로 나가지 않음) |

AEAD suite: `KC_SUITE_ARIA256_GCM` · `KC_SUITE_LEA256_GCM`(키 32 B), `KC_SUITE_ARIA128_GCM` · `KC_SUITE_LEA128_GCM`(키 16 B).
ARIA · LEA 의 192비트 키와 CTR 모드 단독은 공개 서비스로 내보내지 않는다(GCM 의 구성 요소로만 쓴다).

확인 필요:
- KCMVP 검증대상 암호알고리즘 목록(최신판)에 PBKDF2 · KBKDF(SP 800-108 카운터 모드) · ECDH(P-256) 가 이 이름 · 이 매개변수로
  올라 있는지, 그리고 ECDH 를 "키 설정(키 합의)" 으로 분류하는지.
- SP 800-56A 의 KAS 전체(키 확인 · KDF 결합)를 요구하는지, ECC CDH 원시 연산 + 별도 KBKDF 조합으로 충분한지.
- 고정 입력 형식(`Label || 0x00 || Context || [L]_32`)을 검증 시험이 정하는 형식과 맞춰야 하는지.
- ECDSA(P-256) 서명 **검증만** 있는 모듈을 KCMVP 가 "전자서명" 검증대상으로 받는지(서명 생성은 출시 빌드 머신의 도구가 하고 모듈
  밖이다, PRD R1.1), 검증 시험 벡터가 해시 전 메시지(CAVP SigVer)인지 해시값인지.

## 3. 동작 모드

- **검증대상 동작 모드 하나만 둔다**(`approved-only`). 모듈 안에 비검증 알고리즘이 없으므로 모드 전환 · 표시가 필요 없다.
- 프로토콜 호환용 MD5(RTSP Digest) · SHA-1(ONVIF UsernameToken) · CRC32 는 경계 밖 `libs/nvrcore` 에 있고 데이터 보호에 쓰지 않는다.
- 상태가 APPROVED 일 때만 암호 서비스를 준다. 상태 출력은 `kc_get_state` · 반환 코드다.

## 4. 운영 환경

| 항목 | 내용 |
|---|---|
| 운영체제 | Windows 10/11 · Windows Server 2019/2022 x64(개발 · 시험 기준), Linux x86-64(코드는 있으나 이 저장소에서 빌드 시험 전 — **확인 필요**) |
| 컴파일러 | MSVC 2022(`/W4 /permissive- /utf-8`), Linux 는 GCC/Clang |
| 프로세서 | x86-64. SSE2 는 기본, PCLMULQDQ 는 실행 중 감지해 GHASH 를 가속하고 없으면 8비트 표로 처리 |
| 엔트로피 소스 | 운영체제 CSPRNG: Windows `BCryptGenRandom`(BCRYPT_USE_SYSTEM_PREFERRED_RNG), Linux `getrandom`. 모듈 경계 밖의 입력이며 건강 시험을 거친다 |
| 단일 운영자 | 한 프로세스 안에서 쓰인다. 스레드 안전(상태 · 운영 DRBG 는 잠금, 연산은 호출자 컨텍스트별) |

확인 필요: 범용 운영체제 위 소프트웨어 모듈의 시험 운영 환경을 몇 개까지 신청서에 적어야 하는지, 엔트로피 소스를 경계 밖 비검증
입력으로 두는 구성(SP 800-90B 평가 대상 여부)이 허용되는지.

## 5. 동작 상태

```
POWER_OFF ─kc_init()─▶ SELF_TEST ─전부 통과─▶ APPROVED ─조건부 시험 실패 · 수동 자가시험 실패─▶ ERROR
                           └──────실패──────────────────────────────────────────────────────▶ ERROR ─kc_init() 재시도만
```

- APPROVED 가 아니면 모든 암호 서비스가 `KC_ERR_STATE` 를 돌려준다. 이미 만든 AEAD 컨텍스트로 부르는 연산도 같다.
- ERROR 로 들어갈 때 운영 DRBG 상태와 연속 시험 기준 블록을 지운다.
- `kc_last_error` 는 ERROR 로 간 원인을 남긴다(KAT 는 틀린 항목 이름을 모두 적는다). 거부된 호출은 이 값을 덮어쓰지 않는다. 항목별 결과는
  `kc_selftest_report` 로 읽는다.
- 무결성 시험이 틀리면: `Release` 구성은 늘 STRICT(CMake `$<$<CONFIG:Release>:KC_STRICT_INTEGRITY>`, 다른 구성은 `-DKC_STRICT_INTEGRITY=ON` 일 때)라
  ERROR 로 간다. 그 밖의 개발 빌드는 APPROVED 이면서 경고 문구가 남는다. 어느 쪽인지는 `kc_module_info()` 끝의 `strict` · `dev` 로 보인다.
- ERROR 에서 돌아오는 길은 `kc_init()` 재호출뿐이다(자가시험을 처음부터 다시).
- 운영 중 `kc_selftest` 는 상태를 SELF_TEST 로 내리지 않는다(녹화 중단 방지). 실패하면 ERROR. 검증 기준이 수동 자가시험 동안의
  서비스 중지를 요구하면 바꿔야 한다(**확인 필요**).

## 6. 키 관리 요약

- 키 생성: 대칭 키 · 논스는 `kc_random`(HMAC_DRBG), ECDH 개인키는 모듈이 HMAC_DRBG 로 [1, n-1] 에서 뽑는다(FIPS 186-4 B.4.2 방식).
- 키 설정: ECDH P-256 공유 비밀 Z → `kc_kbkdf_hmac_sha256` 로 키 유도. 1단계 응용의 사용처는 없다(Media 는 TLS, PRD R17.4).
- 서명 검증: `kc_ecdsa_p256_verify` 는 공개 값(공개키 · 해시 · 서명)만 받는다 — 비밀 키가 없고 CSP 를 만들지 않는다. 쓰는 곳은 제품
  무결성 매니페스트 · 업데이트 패키지 서명 검증(PRD R21.8)이고, 서명 키(개인키)는 모듈에 없다.
- 파일 키(PRD R2.2): `kc_aead_new_derived(suite, DEK, "nvr-rec-file/2", context)` 가 모듈 안에서 KBKDF 로 유도해 키 스케줄만 남기고
  유도 키 버퍼를 곧바로 지운다 — 파일 키는 모듈 밖으로 나가지 않는다.
- 키 입출력: 모든 키는 C API 인자로 평문 입출력한다(같은 프로세스 안, 보안 수준 1). 모듈은 키를 영구 저장하지 않는다 — 감싼 KEK · DEK 의
  저장은 호출자(`libs/nvrstore`) 몫이다(PRD R1.5).
- 1단계 한계: 평문 DEK 는 모듈 밖 KeyRing 의 잠금 메모리(`SecretBytes`)에 있다(LRU · 유휴 만료 · 제로화). 감싼 키만 모듈에 넣는 키 핸들 API 는
  2단계 후보다(PRD R17.1).
- 제로화: [csp.md](csp.md).
