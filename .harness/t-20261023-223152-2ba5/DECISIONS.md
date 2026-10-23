# 결정 기록 — c1 kcrypto 암호 모듈

## 1. 무결성 시험이 무엇을 측정하나
- options: (a) 실행 파일 전체를 HMAC 하고 링크 뒤 단계에서 값을 박아 넣기 (b) 모듈이 들고 다니는 상수 표(S-box · 라운드 표 · 상수)를 HMAC 하고 기대값은 빌드 때 생성 (c) 값을 소스에 손으로 적기
- chosen: (b) — `kcrypto_integrity_gen` 이 빌드 때 같은 표 · 같은 측정 함수(`src/integrity_mac.cpp`)로 `generated/kc_integrity_value.h` 를 만들고, `kc_init` 이 실행 중 메모리의 표를 volatile 로 읽어 HMAC-SHA256 해 비교한다.
- why: kcrypto 는 정적 라이브러리라 "모듈 바이너리"가 링크하는 실행 파일마다 달라진다. (a) 는 kcrypto 를 쓰는 모든 실행 파일(다른 카드 소유)에 링크 뒤 단계를 더해야 해 범위 밖이다. (c) 는 표를 고칠 때마다 손으로 맞춰야 한다.
- effect: 표가 바이너리 · 메모리에서 바뀌면 개발 빌드는 stderr 경고, `-DKC_STRICT_INTEGRITY=ON` 빌드는 ERROR. 코드 영역까지 넓히려면 실행 파일별 링크 뒤 단계(`add_custom_command(TARGET … POST_BUILD)`)로 바꾸면 된다 — 측정 함수만 교체.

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
- effect: `src/secure_zero.cpp`.

## 10. 성능 최적화 범위
- options: 테이블 ARIA · 8비트 표/PCLMUL GHASH 만 / LEA SSE2 4블록 · ARIA 2블록 엮기 추가 / AES-NI 식 전용 명령(ARIA 는 없음)
- chosen: LEA 는 SSE2(x86-64 기본 명령이라 런타임 감지 불필요)로 CTR 키스트림 4블록을 한 번에, ARIA 는 2블록씩 엮어 처리.
- why: 측정(부하 있는 i7-7700K, --quick)에서 LEA-256-GCM 은 약 450 MB/s 로 목표 300 을 넘었고, ARIA-256-GCM 은 약 120~130 MB/s 로 목표 150 에 조금 못 미친다. 4블록 엮기는 레지스터가 모자라 오히려 느려 2블록으로 했다. 계약상 미달은 실패가 아니다.
- effect: 더 필요하면 ARIA 를 바이트 슬라이스 SIMD(SSSE3 pshufb S-box) 구현으로 바꾼다 — `Aria::encrypt4` 만 교체.

## 11. 이전 시도(t-20261023-215017-e2aa)의 어느 판을 기준으로 다시 세우나
- options: (a) turn 2 판(공유 라이브러리 kcrypto.dll · `.hmac` 파일 무결성 · `kc_module_info` · `kcrypto_cavp` 도구와 ctest `kcrypto_cavp_sample` · 보안정책 초안)을 고쳐서 쓴다 (b) turn 1 판(정적 라이브러리, 계약 1 그대로)을 복원한다
- chosen: (b) — `git archive 0148e93 libs/kcrypto` 로 turn 1 의 `libs/kcrypto` 를 그대로 되살렸다.
- why: 이 카드의 목표와 계약 1 은 "정적 라이브러리 대상 kcrypto" 이고, turn 2 의 R17 작업은 목표 밖이다. 통합 브랜치에서 실패한 1건도 turn 2 가 더한 `kcrypto_cavp_sample`(통합 작업 트리 `build/check/Testing/Temporary/LastTest.log` 확인 — 응답 파일과 기대 파일의 바이트 비교가 줄바꿈 차이로 어긋남)이었다. turn 2 의 알고리즘 소스 변경은 DLL 경계용 이름 바꾸기(`kc_secure_zero` → 내부 `secureZero`)와 기록용 필드 제로화뿐이고 버그 수정은 없었다.
- effect: kcrypto 는 정적 라이브러리이고 `kc_module_info` · `kcrypto_cavp` · `kcrypto.dll.hmac` 은 없다. R17(KCMVP 제출 준비)을 할 때 turn 2 커밋 412e5c4 를 참고해 다시 올리면 된다 — 그때 `run_cavp.cmake` 는 줄바꿈을 정규화해 비교해야 한다.
