# PLAN — 카드 c02: kcrypto 모듈 경계 · KBKDF 파일 키 · 키 사본 제거(작업 목록 K1 · K2)

## 목표
명세: PRD = `git show 46f7450:docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md`(R1.2 · R1.3 · R1.4 · R17.1 · R17.2),
작업 목록 = `git show 46f7450:docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md` 의 K1 · K2. 쓰기 범위 `libs/kcrypto/**` · `docs/kcmvp/**`.
9c20(R17 kcrypto) 작업이 이미 이 브랜치에 있다 — 공유 DLL · `.hmac` · ECDH · KBKDF · `kcrypto_cavp` 는 확인만 하고 남은 것만 했다.

## 진행
K1
- [x] 9c20 판 확인: `kcrypto` SHARED · `kcrypto_algo` OBJECT · `KC_API` · visibility hidden · POST_BUILD `.hmac` · `GetModuleHandleExW`/`dladdr` 무결성
- [x] 상수 표 무결성 잔재: 없음(`integrity_mac.cpp` · `integrity_gen.cpp` 는 모듈 **파일** HMAC 용이라 그대로). 무결성 키를 PRD R17.1 의 `"kcrypto-integrity-v2"` 로
- [x] 시험 훅 분리: `kc_test_inject_failure` · `g_inject` · `injected()` 를 `#ifdef NVR_TEST_HOOKS` 로, `kcrypto_test.h` 의 선언도. 운영 빌드의 `injected()` 는 constexpr 0(`src/internal.h`)
- [x] CMake `kcrypto_add_module()` 로 `kcrypto`(운영) · `kcrypto_testhooks`(같은 소스 + `NVR_TEST_HOOKS` PUBLIC, 다른 DLL 이름, `.hmac` 따로). `kcrypto_state_test` 만 testhooks 링크
- [x] STRICT: `KC_STRICT_GENEX = $<$<OR:$<CONFIG:Release>,$<BOOL:${KC_STRICT_INTEGRITY}>>:KC_STRICT_INTEGRITY>` — 모듈과 `kcrypto_test` 가 같은 식
- [x] `kc_module_info()` 끝 `strict` · `dev`
- [x] `run_cavp.cmake` 줄바꿈 정규화 — 9c20 에서 이미 함(확인)
- [x] 시험: `kcrypto_module_exports`(dumpbin = 헤더 목록, 훅 문자열 없음) · `kcrypto_module_loaded_by_nvr-server/-export`(dumpbin /dependents) · `Integrity.TamperedModuleByteIsDetected`(DLL 사본 1바이트) · 기존 `.hmac` 변조/없음 · 상태기계(ERROR → `kc_init` 재호출 복귀, ERROR 중 기존 ctx seal = `KC_ERR_STATE`)

K2
- [x] `kc_aead_new_derived`(R1.3 계약 시그니처) — `src/module.cpp`, 유도 키는 지역 버퍼 → `setKey` 직후 `kc_secure_zero`
- [x] 자가시험 표: `src/selftest.cpp` 의 `kKats`/`kKatNames`(PRD R1.2 1~13, PBKDF2 KAT(RFC 7914 §11) 새로 · DRBG 둘로 나눔) + 무결성 = 14항목. 모두 돌리고 틀린 이름을 사유에. 조회 `kc_selftest_report`(DECISIONS 1)
- [x] `AeadContext`: `key_[32]` 삭제 · `derived(suite, kdk, label, context)` · `hmacSha256()` 은 deprecated 어댑터(DECISIONS 2)
- [x] `SecretBytes`(`include/kcrypto/secret_bytes.hpp`): 페이지 할당 + VirtualLock/mlock · 이동만 · 소멸 때 제로화 + 잠금 해제
- [x] `kcrypto_bench`: 첫 줄 CPU 모델 · 클럭 · 구현 경로, MB/s · µs/KB, 16 KB p50 · 200 KB p99(ARIA-256 · LEA-256), `--check`
- [x] 시험: `tests/test_kbkdf.cpp`(CAVP 40건 ≥ 3 · outlen 0 / 2^29 → PARAM · derived = kbkdf + aead_new 같은 암호문 · 인자 검사 · `AeadContext::derived`) · `AeadContext.HoldsNoKeyBytes`(sizeof · 메모리 패턴) · `KcState.KatFailureNamesFailedItems` · `KcApi.SelftestReportListsEveryItem` · `tests/test_secret_bytes.cpp`
- [x] `docs/kcmvp/` 갱신: security-policy(경계 · 시험 훅 모듈 · STRICT · 파일 키 · 1단계 한계) · csp(파일 키 행 · 모듈 밖 보관 절) · self-tests(PRD 번호 표 · 결과 조회) · interface-spec · roles-services · design-source-map · README(형상 · 벤치)
- [x] 전체 `scripts/check.ps1`(아래 "검증")

## 코드 지도(새로 온 사람용)
| 파일 | 내용 |
|---|---|
| `libs/kcrypto/CMakeLists.txt` | `KC_STRICT_GENEX` · `kcrypto_add_module()` → `kcrypto` / `kcrypto_testhooks` · 벤치 · CAVP 도구 |
| `libs/kcrypto/include/kcrypto/kcrypto.h` | C API — 이번에 `kc_selftest_item` · `kc_selftest_report` · `kc_aead_new_derived` 를 더함 |
| `libs/kcrypto/include/kcrypto/kcrypto_test.h` | `KC_INJECT_*` 상수(늘) · `kc_test_inject_failure`(NVR_TEST_HOOKS 만) |
| `libs/kcrypto/include/kcrypto/aead_context.hpp` · `secret_bytes.hpp` | 호출자 쪽 C++ 래퍼(경계 밖) |
| `libs/kcrypto/src/module.cpp` | 상태기계 · C API · `g_selftest` 결과 표 · `newAead` · `selftestPasses` |
| `libs/kcrypto/src/selftest.cpp` | 항목별 KAT 함수 · `kKats` · `kKatNames` · `runKats` — K3 는 여기에 ECDSA 를 더하고 `internal.h` 의 `kKatCount` 를 14 로 |
| `libs/kcrypto/tests/check_module.cmake` | 내보내기 · 의존 목록 시험 스크립트 |
| `docs/kcmvp/` | KCMVP 산출물 |

## 검증(이 세션에서 돌린 명령과 결과)
- `cmake --build build/check --config Release --target kcrypto kcrypto_testhooks kcrypto_test kcrypto_state_test kcrypto_bench kcrypto_cavp` → 성공, `warning C` 0
- `ctest --test-dir build/check -C Release -R "kcrypto|Kc|Kbkdf|AeadContext|SecretBytes|Integrity|Zeroize|Ecdh|…" -j 4` → 62 중 60 통과. 실패 2건은 `kcrypto_module_loaded_by_nvr-server/-export` — 그때 앱을 아직 빌드하지 않아서(전체 빌드 뒤 다시 확인, 아래)
- `kcrypto_module_exports` 출력: "내보낸 심볼 21개 = kcrypto.h, 시험 훅 없음"
- `kcrypto_bench --quick --check`(부하 중): ARIA-256-GCM 103 MB/s · 16 KB p50 0.113 ms · 200 KB p99 5.3 ms(미달 → rc=1), LEA-256-GCM 425 MB/s · 16 KB p50 0.036 ms · 200 KB p99 1.56 ms. `--check` 없으면 rc=0
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → **종료 코드 0, ctest 328/328 통과**(비활성 2 는 원래 Disabled).
  `kcrypto_module_loaded_by_nvr-server` · `…_nvr-export` · `kcrypto_module_exports` 모두 통과. 빌드 경고는 의도한 C4996 1건
  (`libs/nvrstore/src/block.cpp:75` 의 deprecated `hmacSha256` 호출) — nvrstore · nvr-server · nvr-export 시험은 어댑터로 그대로 통과.
- 그 뒤 `src/module.cpp` 의 줄 순서만 되돌리고(동작 같음) `kcrypto` · `kcrypto_testhooks` 를 다시 빌드, kcrypto 관련 ctest 36개 다시 통과.

## 남은 일 · 한계
- 다른 카드: K3(ECDSA)는 `kKats` 에 14번을 더한다. E1(`GET /system/crypto`)은 `kc_selftest_report` 를 쓴다. S1 은 헤더 태그를 파일 키(`AeadContext::derived`)로 바꾸고, c38 이 `hmacSha256` 어댑터를 지운다. S3(KeyRing)는 평문 DEK 를 `SecretBytes` 에 둔다.
- PRD 변경 필요: DECISIONS 끝 절.
- `kcrypto_testhooks` 는 cmake/ 의 VERSIONINFO 지연 호출 목록에 없다(시험 전용이라 필요 없음).
- Linux 빌드(nm -D · mlock · sysconf)는 코드만 있고 빌드 시험 전.
