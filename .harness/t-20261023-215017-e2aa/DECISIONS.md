# 결정 기록 — c1 kcrypto 암호 모듈

## 1. 무결성 시험이 무엇을 측정하나 (R17 추가 지시로 바뀜)
- options: (a) 모듈 바이너리 파일 전체를 HMAC 하고 빌드 후 단계에서 기준값 파일을 둔다 (b) 모듈이 들고 다니는 상수 표만 HMAC 하고 기대값을 빌드 때 헤더로 생성 (c) 값을 소스에 손으로 적기
- chosen: (a). 처음에는 kcrypto 가 정적 라이브러리라 (b) 를 골랐지만, 추가 지시(PRD R17.1)로 kcrypto 가 공유 라이브러리가 되면서 (a) 로 바꿨다. POST_BUILD 에서 `kcrypto_integrity_gen` 이 `$<TARGET_FILE:kcrypto>.hmac`(16진수 64자)을 쓰고, `kc_init` 이 자기 모듈 파일(Windows `GetModuleHandleExW(FROM_ADDRESS)` + `GetModuleFileNameW`, Linux `dladdr`)을 HMAC 해 비교한다. HMAC 키는 공개 고정값(`kcrypto-integrity-v1`) — 변조 탐지가 목적이다.
- why: 지시된 방식 그대로이고, 모듈 바이너리 하나가 경계가 되어 코드 영역까지 덮는다.
- effect: `.hmac` 이 없거나 틀리면 개발 빌드는 APPROVED + 경고(`kc_last_error`, stderr), `-DKC_STRICT_INTEGRITY=ON` 빌드는 ERROR. 바이너리를 빌드 뒤에 바꾸면(코드 서명 등) 서명 단계 뒤에 `kcrypto_integrity_gen` 을 다시 돌려야 한다.

## 2. LEA 표준 벡터의 출처
- options: (a) TTAK.KO-12.0223 문서 예제만(128/192/256) (b) 문서 예제 + KCMVP 검증기준 V3.0 KAT + KISA 참조 구현 lea_vs.c 벡터
- chosen: (b). 문서 예제 중 원문에서 직접 확인할 수 있었던 것은 LEA-256(`0f1e2d3c…` → `d651aff6…`)이고, 128/192 는 KCMVP 검증기준 V3.0(같은 표준의 검증용 KAT)과 KISA 참조 구현 벡터로 덮었다. 시험이 128/192/256 셋 다 덮는지 키 길이 집합으로 확인한다.
- why: KISA 원본 배포처(seed.kisa.or.kr)는 신청 양식 뒤에 있어 받을 수 없었다. 기억에 의존한 바이트는 넣지 않았다 — 모든 벡터는 원문 파일에서 스크립트로 옮겼다(`tests/kat_vectors.inc` 머리 주석에 출처).
- effect: NCSC 의 공식 벡터를 받으면(PRD Q2) `tests/kat_vectors.inc` 에 배열을 더하면 된다.

## 3. LEA-GCM 공개 벡터
- options: (a) KISA 사이트 원본 (b) KCMVP 검증기준 V3.0 의 LEA-GCM 벡터를 그대로 실은 리눅스 커널 패치("crypto: add LEA testmgr tests" v6, NSR 이동수 · 출처 KCMVP 명시)
- chosen: (b) — 6개(128 · 192 · 256 각 2개).
- why: (a) 는 내려받을 수 없었고 (b) 는 출처가 KCMVP 로 명시된 공개 사본이다.
- effect: 원본을 받으면 같은 배열 형식으로 바꿔 넣는다.

## 4. 엔트로피 건강 시험 경계값
- options: 바이트당 최소 엔트로피 H 를 8(이상적) 또는 4(보수적)로 가정
- chosen: H=4, α=2^-20 → 반복 횟수 시험 경계 6, 적응 비율 시험 창 512 · 경계 62. 시동 때 1024 표본, 운영 중에는 엔트로피를 뽑을 때마다 이어서 센다.
- why: 운영체제 CSPRNG 출력이라 실제로는 거의 8비트지만, H=8 로 잡으면 경계(4 · 13)가 낮아져 정상 소스에서도 드물게 경보가 난다(장기 운영에서 ERROR = 녹화 중단).
- effect: `src/entropy.cpp` 의 상수 3개.

## 5. 실패 종류별 반환값과 kc_last_error
- options: 조건부 시험 실패를 KC_ERR_SELFTEST / KC_ERR_ENTROPY / KC_ERR_STATE 중 무엇으로
- chosen: KAT · 무결성 · DRBG 연속 출력 실패 = KC_ERR_SELFTEST, 엔트로피 소스 · 건강 시험 실패 = KC_ERR_ENTROPY, ERROR · POWER_OFF 에서 거부 = KC_ERR_STATE. 거부할 때는 kc_last_error 를 덮어쓰지 않는다(ERROR 로 간 원인을 남긴다).
- why: 호출자가 원인을 구분할 수 있고, 거부가 반복돼도 첫 원인이 남는다.
- effect: `src/module.cpp`.

## 6. 운영 중 kc_selftest 동안의 상태
- options: (a) SELF_TEST 로 내렸다가 통과하면 APPROVED (b) APPROVED 를 유지하고 실패할 때만 ERROR
- chosen: (b)
- why: 관리 API 에서 재시험할 때 녹화 스레드의 암호화가 그동안 KC_ERR_STATE 로 거부되면 녹화 공백이 생긴다(PRD 목표 1).
- effect: `kc_selftest` 에서 상태 저장 두 줄을 더하면 (a) 로 바뀐다.

## 7. 운영 DRBG 재시드 주기
- options: SP 800-90A 상한(2^48 요청)까지 / 더 짧게
- chosen: 생성 호출 2^16 번마다 OS 엔트로피로 재시드(kc_random 은 1 KiB 씩 생성).
- why: 장기 운영(TTA 1주 시험)에서 새 엔트로피를 주기적으로 섞고, 재시드 경로가 실제로 돌게 한다(`KcApi.RandomProducesDistinctOutput` 이 넘긴다).
- effect: `src/module.cpp` 의 `kReseedEvery`.

## 8. CTR 카운터 증가 방식
- options: GCM 전용 inc32 / SP 800-38A 의 128비트 증가
- chosen: 128비트 빅 엔디언 증가 하나로 CTR · GCM 을 함께 처리.
- why: 논스 12바이트 GCM 은 카운터 2 부터 시작하고 평문 상한(2^36-32 B, API 가 거부)까지 하위 32비트가 넘치지 않으므로 inc32 와 결과가 같다. 그러면서 KISA LEA-CTR 벡터(128비트 증가)를 같은 코드로 시험할 수 있다.
- effect: `detail/gcm.hpp` 의 `ctrXor`.

## 9. kc_secure_zero 구현
- options: Windows 는 SecureZeroMemory · 나머지는 volatile / 모든 플랫폼 volatile
- chosen: 모든 플랫폼에서 volatile 포인터 바이트 쓰기.
- why: SecureZeroMemory 도 같은 방식이고, windows.h 없이 한 구현으로 Linux 와 동작이 같다.
- effect: `src/secure_zero.cpp` 의 `kcrypto::secureZero`(C API `kc_secure_zero` 는 이것을 감싼다).

## 10. 성능 최적화 범위
- options: 테이블 ARIA · 8비트 표/PCLMUL GHASH 만 / LEA SSE2 4블록 · ARIA 2블록 엮기 추가 / AES-NI 식 전용 명령(ARIA 는 없음)
- chosen: LEA 는 SSE2(x86-64 기본 명령이라 런타임 감지 불필요)로 CTR 키스트림 4블록을 한 번에, ARIA 는 2블록씩 엮어 처리.
- why: 측정(부하 있는 i7-7700K, --quick)에서 LEA-256-GCM 은 약 450 MB/s 로 목표 300 을 넘었고, ARIA-256-GCM 은 약 120~130 MB/s 로 목표 150 에 조금 못 미친다. 4블록 엮기는 레지스터가 모자라 오히려 느려 2블록으로 했다. 계약상 미달은 실패가 아니다.
- effect: 더 필요하면 ARIA 를 바이트 슬라이스 SIMD(SSSE3 pshufb S-box) 구현으로 바꾼다 — `Aria::encrypt4` 만 교체.

## 11. 모듈 경계를 공유 라이브러리로 나누는 방법 (R17.1)
- options: (a) 모든 소스를 공유 라이브러리 하나에 넣고, 시험은 C API 로만 (b) 알고리즘을 OBJECT 라이브러리 `kcrypto_algo` 로 두고 공유 라이브러리 `kcrypto` · 시험 · 도구가 같은 목적 파일을 쓴다 (c) C++ 클래스도 내보낸다
- chosen: (b). `kcrypto`(SHARED, 대상 이름 그대로)는 `kcrypto_algo` 를 PRIVATE 로 링크하고, `kcrypto.h` 의 C 함수만 `KC_API` 로 내보낸다(dumpbin 로 확인한 내보내기 17개: kcrypto.h 16개 + 시험 훅). `kcrypto_test` 는 KAT 를 위해 `kcrypto_algo` 를 직접 링크한다.
- why: (a) 로는 ARIA · LEA 블록 · CTR · DRBG(외부 엔트로피 주입) KAT 를 할 수 없다. (c) 는 "내부 C++ 심볼 비공개" 지시에 어긋난다. 알고리즘 코드는 C API 에 기대지 않게 `kc_secure_zero` 대신 내부 `kcrypto::secureZero` 를 쓴다.
- effect: 알고리즘 KAT 는 같은 소스 · 같은 목적 파일을 시험하고, 상태기계 · AEAD · 무결성은 실제 DLL 을 시험한다.

## 12. kcrypto.dll 을 쓰는 다른 실행 파일의 위치 (다른 카드에 알릴 것)
- options: 실행 파일마다 DLL 을 복사하는 단계를 둔다 / 루트의 `CMAKE_RUNTIME_OUTPUT_DIRECTORY`(build/bin/<구성>)에 모두 모이는 것에 기댄다
- chosen: 후자. `kcrypto.dll` 과 `kcrypto.dll.hmac` 은 build/bin/<구성>/ 에 생긴다.
- why: 루트가 이미 모든 실행 파일을 그 폴더에 모으므로 다른 카드는 고칠 것이 없다.
- effect: **다른 카드에 바라는 것**: 실행 파일의 `RUNTIME_OUTPUT_DIRECTORY` 를 따로 바꾸는 대상(예: 도구 폴더 · 설치 패키지)은 `kcrypto.dll` 과 `kcrypto.dll.hmac` 을 함께 복사해야 한다(`$<TARGET_FILE:kcrypto>` · `$<TARGET_FILE:kcrypto>.hmac`). `.hmac` 을 빠뜨리면 개발 빌드는 경고, 검증 빌드는 ERROR 가 된다. 설치(install) 규칙도 두 파일을 같은 폴더에 둬야 한다.

## 13. 시험 훅 kc_test_inject_failure 를 DLL 에서 내보내기
- options: 항상 내보낸다 / 빌드 옵션으로 뺀다
- chosen: 항상 내보낸다(상태기계 시험이 DLL 에 대고 실패를 주입해야 한다).
- why: 계약 1 이 이 훅을 정했고, 상태기계 시험(kcrypto_state_test)이 실제 모듈 경계를 시험해야 한다.
- effect: 검증 제출 빌드에서는 훅을 빼는 옵션(예: `KC_TEST_HOOKS=OFF` → 정의 없음)을 더하고 상태기계 시험은 그 빌드에서 끈다. 보안정책 초안에 적어 두었다.

## 14. kc_module_info 의 빌드 식별자 · 모드 문자열
- options: 빌드할 때마다 바뀌는 시각 / 구성(configure) 때의 git 해시 / 버전만
- chosen: `"kcrypto 0.1.0 <git 해시 12자리> approved-only"`. git 이 없으면 UTC 날짜(yyyymmdd). 모드는 검증대상 모드만 두므로 `approved-only` 고정.
- why: 소스 형상과 바로 이어지는 값이 검증 시 형상 식별에 맞다. 시각을 쓰면 같은 소스도 빌드마다 달라진다.
- effect: 구성을 다시 하지 않으면 해시가 갱신되지 않는다(CMake 다시 구성 시 갱신). `_kc_version` 은 모듈 버전으로 따로 올린다.

## 15. kcrypto_cavp 의 형식과 구현 경로
- options: NCSC 형식을 추정해 맞춘다 / 단순한 "이름 = 16진수" 블록 형식 / C API 로만 구현
- chosen: 단순 블록 형식(`tools/kcrypto_cavp.cpp` 머리 주석), 알고리즘은 `kcrypto_algo` 목적 파일을 직접 쓴다.
- why: NCSC 배포 형식 원본을 받을 수 없었고, 원시 블록 · CTR · 외부 엔트로피 DRBG 는 C API 에 없다(공개 API 를 늘리지 않는다).
- effect: 견본 `tests/cavp/sample.req` → `sample.rsp`(ctest `kcrypto_cavp_sample`). 실제 형식을 받으면 파서만 바꾼다.

## 16. 보안정책 초안의 위치
- options: 지시대로 `docs/kcmvp/` / 이 카드의 쓰기 범위 안 `libs/kcrypto/docs/kcmvp/`
- chosen: `libs/kcrypto/docs/kcmvp/security-policy.md`.
- why: 이 작업은 `libs/kcrypto/**` 밖에 쓸 수 없다(하네스가 막는다).
- effect: **바뀌어야 할 것**: 통합 때 이 파일을 `docs/kcmvp/security-policy.md` 로 옮긴다(내용은 PRD R17.2 항목 순서대로 썼다).

## 17. 개발 빌드의 무결성 경고를 어디에 남기나
- options: stderr 만 / `kc_last_error` 에도(APPROVED 인 채로)
- chosen: 둘 다. 통과하면 `kc_last_error` 는 빈 문자열, 경고면 "경고(개발 빌드라 계속함): 무결성 시험: …".
- why: "경고 상태만 기록" 지시 — 관리 API · 진단 화면이 상태를 읽을 수 있어야 한다.
- effect: `src/module.cpp` 의 `kc_init` 끝(`g_lastError = warning`).
