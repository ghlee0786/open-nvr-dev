# PLAN — c1 kcrypto 암호 모듈 (factory f-20261023-213639-5880, 재시도)

## 목표
`libs/kcrypto` 를 PRD R1(docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md) 과 계약 1 그대로 만든다:
ARIA-128/192/256 · LEA-128/192/256 · CTR · GCM(8비트 표 GHASH + PCLMULQDQ 런타임 감지) · SHA-256 · HMAC-SHA256 ·
HMAC_DRBG · PBKDF2 를 직접 구현, 모듈 상태기계(자가시험 · 조건부 시험 · 실패 주입), `kcrypto::AeadContext`, `kcrypto_bench`.
쓰기 범위는 `libs/kcrypto/**` 뿐(루트 CMake · tests/CMakeLists · PRD 는 고치지 않는다).

## 이번 재시도의 배경
- 이전 시도(작업 t-20261023-215017-e2aa)는 turn 1(0148e93)에서 계약 그대로 정적 라이브러리를 만들어 check.ps1 을 통과했고,
  turn 2(412e5c4)에서 목표 밖인 PRD R17 작업(kcrypto.dll 공유 라이브러리화 · `.hmac` 파일 무결성 · `kc_module_info` ·
  `kcrypto_cavp` 도구 · 보안정책 초안)을 더했다.
- 통합 브랜치에서 실패한 1건은 turn 2 가 더한 ctest `kcrypto_cavp_sample` 이었다. 통합 작업 트리는 `core.autocrlf=true` 라
  `tests/cavp/sample.rsp` 가 CRLF 로 체크아웃되고, 도구가 쓴 LF 응답과 `cmake -E compare_files` 바이트 비교가 어긋났다
  (`.harness-worktrees/f-20261023-213639-5880-int/build/check/Testing/Temporary/LastTest.log` 에서 확인).
- 그래서 turn 1 판을 `git archive 0148e93 libs/kcrypto | tar -x` 로 그대로 복원했다(DECISIONS 11). turn 2 의 알고리즘 소스 변경은
  DLL 경계용 이름 바꾸기뿐이라 잃는 버그 수정은 없다. 복원한 판에는 줄바꿈에 민감한 파일 비교 시험이 없다.

## 진행
- [x] 공개 헤더: `include/kcrypto/kcrypto.h`(R1.3 그대로) · `aead_context.hpp` · `kcrypto_test.h` · `detail/{bytes,aria,lea,gcm,sha256,hmac,hmac_drbg}.hpp`
- [x] ARIA 테이블 구현(`src/aria.cpp`, 표는 `src/tables.cpp` 에서 constexpr 생성)
- [x] LEA(`src/lea.cpp`, CTR 용 SSE2 4블록 경로 `encrypt4`)
- [x] CTR · GCM(`detail/gcm.hpp`) · GHASH 8비트 표 + PCLMULQDQ(`src/ghash.cpp`)
- [x] SHA-256 · HMAC · PBKDF2 · HMAC_DRBG(`src/sha256.cpp` `src/hmac.cpp` `src/hmac_drbg.cpp`)
- [x] 엔트로피(BCryptGenRandom / getrandom) + 반복 횟수 · 적응 비율 간이 시험(`src/entropy.cpp`)
- [x] 상태기계 · C API(`src/module.cpp`), 시동 KAT(`src/selftest.cpp`), 무결성(`src/integrity*.cpp` + 빌드 도구 `kcrypto_integrity_gen`)
- [x] `kc_secure_zero`(volatile) · 키 스케줄 · 중간값 제로화
- [x] `kcrypto_bench`(+ ctest `kcrypto_bench_quick`)
- [x] 시험: `kcrypto_test`(KAT · C API · AeadContext) · `kcrypto_state_test`(상태기계, 별도 실행 파일)
- [x] 이 작업 트리에서 `scripts/check.ps1` 재검증(아래 "검증")

## 코드 지도(새로 온 사람용)
| 파일 | 내용 |
|---|---|
| `libs/kcrypto/CMakeLists.txt` | 정적 대상 `kcrypto`, 실행 파일 `kcrypto_bench`(build/bin), 빌드 도구 `kcrypto_integrity_gen`(→ `generated/kc_integrity_value.h`), 옵션 `KC_STRICT_INTEGRITY` |
| `src/tables.cpp` | 모든 상수 표(ARIA SB1..4 · 라운드 표 T1/T2 · C1..C3, LEA δ, SHA-256 K, GHASH 감산 표). 무결성 측정 대상 목록 `kIntegrityRegions` |
| `src/aria.cpp` | 확산층 A = DW∘DB∘DW∘M 분해(M 은 표에 합침). 홀/짝 라운드 묶음, 2블록 엮기 |
| `src/module.cpp` | 상태 `g_state`(atomic) · `g_mu`(상태 전이 · 운영 DRBG · 마지막 오류) · 연속 출력 시험 · 재시드(2^16 호출마다) · AEAD 컨텍스트 |
| `src/selftest.cpp` | 시동 · 수동 KAT(ARIA·LEA 암복호, ARIA-256-GCM · LEA-128-GCM 암복호 + 태그 거부, SHA-256, HMAC, DRBG 인스턴스화/생성/재시드) |
| `tests/kat_vectors.inc` | 원문에서 스크립트로 옮긴 벡터(출처는 파일 머리 주석) |
| `tests/test_state.cpp` | 실패 주입 3종 × (kc_init 실패 → ERROR → 전 API KC_ERR_STATE → 해제 → 재시도 APPROVED), 운영 중 DRBG 반복 → ERROR, 수동 자가시험 실패 → ERROR |

시험 벡터 출처: ARIA RFC 5794 부록 A · ARIA-GCM RFC 8269 A.2 · LEA TTAK.KO-12.0223 예제(256) + KCMVP 검증기준 V3.0
(리눅스 커널 LEA testmgr 패치 v6 사본) + KISA lea_vs.c(Crypto++ TestVectors/lea.txt) · LEA-GCM KCMVP 검증기준 V3.0 ·
SHA-256 FIPS 180-4 예제 + 백만 'a' · HMAC RFC 4231 1~7 · HMAC_DRBG NIST CAVP drbgtestvectors.zip(no_reseed · pr_false 각 8개) ·
PBKDF2 RFC 7914 §11 두 벡터.

## 발견
- RFC 5794 의 SB4 표 0x0d 칸이 " 9" 로 인쇄돼 있다 → SB3 · SB4 는 SB1 · SB2 의 역함수로 constexpr 생성(옮겨 적기 오류 차단).
- ARIA 4블록 엮기는 x64 범용 레지스터가 모자라 오히려 느렸다 → 2블록.
- 같은 머신에서 다른 작업자들이 병렬 빌드 중이라 벤치 절대값이 ±30% 흔들린다.
- 하네스 작업 트리는 `core.autocrlf=true` 다 — 저장소에 넣은 텍스트 파일을 바이트 단위로 비교하는 시험은 만들지 않는다.

## 검증(이 세션에서 돌린 명령과 결과)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 85`
  (비활성 2개 `ProcessHelper.*` 는 c2 소유로 원래 Disabled). 빌드 로그에 `warning C` 0건(MSVC /W4).
  kcrypto 쪽 33개(`kcrypto_bench_quick` + `kcrypto_test` 26 + `kcrypto_state_test` 6) 모두 통과.
- `build/check/bin/Release/kcrypto_test.exe` → 26 tests PASSED, `kcrypto_state_test.exe` → 6 tests PASSED(한 프로세스 연속 실행).
- `ctest --test-dir build/check -C Release -R "kcrypto|Inject|KcState|Aria|Lea|Gcm|Sha256|Hmac|Pbkdf2|Aead|KcApi" -j 8` → 33/33 통과(병렬).
- `kcrypto_bench --quick` → 약 0.8초, GHASH PCLMULQDQ 가속. ARIA-256-GCM 130.0 MB/s(목표 150 미달 — 실패 아님),
  LEA-256-GCM 500.4 MB/s, SHA-256 195.7 MB/s.

## 남은 일 · 한계
- ARIA-256-GCM 이 R1.4 목표 150 MB/s 에 조금 못 미칠 수 있다(부하 상태 측정, 계약상 실패 아님). 더 필요하면 SSSE3 pshufb 바이트 슬라이스 ARIA 로 `Aria::encrypt4` 를 바꾼다(DECISIONS 10).
- Linux 빌드(getrandom · GCC target 속성 경로)는 코드만 있고 빌드해 보지 않았다.
- NCSC 공식 KCMVP 벡터로 다시 돌리기(PRD Q2)는 벡터를 받은 뒤 `tests/kat_vectors.inc` 에 더한다.
- 무결성 시험은 상수 표 대상(DECISIONS 1) — 코드 영역까지는 실행 파일별 링크 뒤 단계가 필요(다른 카드 소유 대상).
- PRD R17(KCMVP 제출 준비: DLL 경계 · CAVP 도구 · 보안정책)은 이 카드 밖이다. 할 때는 412e5c4 를 참고한다(DECISIONS 11).
