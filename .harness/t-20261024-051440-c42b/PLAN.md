# PLAN — 카드 c03: ECDSA P-256 서명 검증 · 모듈 정보 버전(작업 목록 K3 · O1 의 kcrypto 부분)

## 목표
명세: PRD = `git show 46f7450:docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md`(R1.1 · R1.2 14번 · R1.3 · R17.1 · R17.2 · R21.1 · R21.8),
작업 목록 = `git show 46f7450:docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md` 의 K3 와 O1(`kc_module_info` 문자열). 쓰기 범위 `libs/kcrypto/**` · `docs/kcmvp/**`.
c01(빌드 정보 `nvr_buildinfo`) · c02(K1 · K2 — 자가시험 표 · `kc_selftest_report`)가 이미 들어와 있다.

완료 기준: SigVer 벡터 정상 수락 · 변조 거부 · 곡선 밖 공개키 거부 · 자가시험 15항목 · `kc_selftest_report` 15항목 · `kc_module_info` 에 제품 버전.

## 진행
- [x] `kc_ecdsa_p256_verify(pub[65], hash[32], sig[64])` — `include/kcrypto/kcrypto.h`(PRD R1.3 의 계약 주석 그대로) · `src/module.cpp`
  - APPROVED 아니면 `KC_ERR_STATE`. 널 · 공개키 검증 실패(0x04 · 좌표 < p · 곡선 위) → 그 호출만 `KC_ERR_PARAM`(상태 유지). 틀린 서명 · r, s 범위 밖 → `KC_ERR_AUTH`(DECISIONS 2)
- [x] 알고리즘: 새 `src/ecdsa_verify.cpp`(`p256::ecdsaVerify` — FIPS 186-4 6.4.2, 위수 n 몽고메리 산술 · 페르마 역원) + `src/p256.cpp` 의 `linearCombinationX`(x(u1·G + u2·Q), ECDH 와 같은 `scalarMul` · `addPoints` 재사용). 선언은 `include/kcrypto/detail/p256.hpp`. `kcrypto_algo` 소스 목록에 추가(DECISIONS 5)
- [x] 자가시험 14번 `ECDSA-P256`(`src/selftest.cpp` 의 `katEcdsa`): SigVer [P-256,SHA-256] 넷째 벡터(P) 수락 · 해시 1비트 · r 1비트 변조 거부 · 곡선 밖 공개키 거부. `src/internal.h` `kKatCount` 13 → 14 → 결과 표 15항목(무결성 마지막)
- [x] O1: `kc_module_info()` = `"kcrypto 0.1.0 NVR-<제품 버전>-b<NNNN>-<커밋 12자> approved-only <strict|dev>"`(DECISIONS 1). 모듈 대상이 `nvr_buildinfo` 를 링크(대상은 libs/nvrcore 에서 나중에 정의 — 이름으로만 링크). 옛 `KC_BUILD_ID`(kcrypto 자체 git 호출) 삭제
- [x] 시험 벡터 도구 `kcrypto_cavp` 에 `ECDSA-SIGVER`(NIST SigVer 원문 형식, 파일 이름 `SigVer`)(DECISIONS 4) + 견본 `tests/cavp/SigVer.req/.rsp` · ctest `kcrypto_cavp_SigVer`
- [x] 시험: 새 `tests/test_ecdsa.cpp`(CAVP 15건 · C API · 비트 변조 · r/s = 0 · n · 2^256-1 · 형식 오류 → PARAM + APPROVED 유지 · -Q 는 AUTH), `tests/kat_vectors.inc` 에 `kEcdsaP256SigVer`(+ `test_util.hpp` 의 `EcdsaVec`), `test_api.cpp`(15항목 이름 · module_info 빌드 식별자 = `nvr_buildinfo.h` 값), `test_state.cpp`(15항목 · 주입 시 `ECDSA-P256` 이름 · ERROR 에서 `kc_ecdsa_p256_verify` = `KC_ERR_STATE`)
- [x] `docs/kcmvp/` 갱신: self-tests(14번 · 조건부 표 · 시험 목록 · 15항목) · security-policy(알고리즘 표 · 경계 소스 · 내보내기 22개 · 키 관리 · 확인 필요) · interface-spec · roles-services · csp(PSP: ECDSA 공개키 · 서명 · 해시 — CSP 없음) · design-source-map · cavp-format(ALG 표 · 확인한 것 · 한계) · README(형상 문자열)
- [x] 전체 `scripts/check.ps1`(아래 "검증")

## 코드 지도(새로 온 사람용)
| 파일 | 내용 |
|---|---|
| `libs/kcrypto/include/kcrypto/kcrypto.h` | C API — 이번에 `kc_ecdsa_p256_verify` 를 더함(내보내기 22개) |
| `libs/kcrypto/include/kcrypto/detail/p256.hpp` | 모듈 안 P-256 함수 — `ecdsaVerify` · `linearCombinationX` 추가 |
| `libs/kcrypto/src/ecdsa_verify.cpp` | 위수 n 산술(`mul` CIOS, `kN0Inv` 는 constexpr 뉴턴, `kR2` 는 constexpr 두 배 512번) · `ecdsaVerify` |
| `libs/kcrypto/src/p256.cpp` | 체 · 점 연산(9c20). 끝에 `linearCombinationX` |
| `libs/kcrypto/src/selftest.cpp` · `src/internal.h` | KAT 표 1~14(`katEcdsa`), `kKatCount = 14` |
| `libs/kcrypto/src/module.cpp` | `kc_module_info`(nvr_buildinfo.h 로 처음 부를 때 한 번 만든 정적 문자열) · `kc_ecdsa_p256_verify` |
| `libs/kcrypto/tools/kcrypto_cavp.cpp` | `ecdsaSigVer` 블록 처리 |
| `libs/kcrypto/tests/test_ecdsa.cpp` | ECDSA 시험 |

## 발견한 것
- c01 의 `nvr_buildinfo` 대상은 `libs/nvrcore/CMakeLists.txt` 가 `cmake/NvrBuildInfo.cmake` 를 include 해 만든다 — `libs/kcrypto` 가 먼저 처리되지만 `target_link_libraries` 는 생성 단계에서 풀리므로 이름으로 링크하면 된다(nvrcore 주석이 이미 그렇게 안내).
- `nvr_buildinfo.h` 에는 구성 시각 · 커밋이 들어 있어 cmake 를 다시 돌리면 `module.cpp` 가 다시 컴파일되고 `kcrypto.dll` · `.hmac` 이 다시 만들어진다(무결성 기준값은 빌드 후 단계가 함께 쓰므로 문제 없음).
- 받은 SigVer 원문을 Python `cryptography` 46.0.5 로 따로 검증 → 15개 P/F 가 원문 Result 와 모두 같음. 원문 [P-256,SHA-256] 15블록을 `kcrypto_cavp` 로 돌린 응답도 원문 Result(괄호 사유 뺌)와 같음.
- PRD 변경 필요(R17.1 형상 식별): 빌드 식별자 모양 `<제품 이름>-<제품 버전>-b<빌드 번호>-<커밋 12자>` 를 적는다(DECISIONS 1). R1.2 표의 `kc_selftest_report` 이름 열에 `ECDSA-P256`(14번)을 적으면 `GET /system/crypto` 의 `tests[].name` 이 계약이 된다(c02 DECISIONS 의 제안과 같음).

## 검증(이 세션에서 돌린 명령 · 결과)
- `cmake --build build/check --config Release --target kcrypto kcrypto_testhooks kcrypto_test kcrypto_state_test kcrypto_cavp kcrypto_bench` → 성공, 경고 · 오류 없음
- `ctest --test-dir build/check -C Release -R "kcrypto|Kc|Ecd|…"` → 62개 중 60 통과. 실패 2건은 `kcrypto_module_loaded_by_nvr-server/-export` — 그때 nvr-server · nvr-export 를 빌드하지 않아서(전체 검사에서 통과 확인, 아래)
  - `EcdsaP256.CavpSigVer` · `CApiAcceptsValidAndRejectsTampered` · `RejectsSignatureOutOfRange` · `FormatErrorsAreParamAndKeepState` · `KcApi.ModuleInfoIdentifiesBuild` · `KcApi.SelftestReportListsEveryItem` · `KcState.KatFailureNamesFailedItems` · `kcrypto_cavp_SigVer` · `kcrypto_module_exports` 통과
- `kcrypto_bench --quick` 둘째 줄: `kcrypto 0.1.0 NVR-0.1.0-b0000-337a8743d5b9 approved-only strict`
- `kcrypto_cavp SigVer.req`(NIST 원문 [P-256,SHA-256] 15블록, Result 줄 지움) → `블록 15 개, 오류 0 개`, Result 15개가 원문과 같음
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → (결과는 아래 "전체 검사")

## 전체 검사
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0. `100% tests passed, 0 tests failed out of 338`
  (Total Test time 581 s, `ProcessHelper.Sleep` · `SpawnAndSleep` 2건은 원래 Disabled). c02 직후 328개 → 이번에 ECDSA 4 · `kcrypto_cavp_SigVer` 1 등이 늘었다.
  `kcrypto_module_loaded_by_nvr-server/-export` · `kcrypto_module_exports`(내보내기 22개 = 헤더) 통과.
- 문서(`docs/kcmvp/`) · DECISIONS · PLAN 만 검사 시작 뒤에 고쳤다(코드 변경은 모두 검사 전).

## 남은 일
- 없음(이 카드 범위). 서버 쪽 사용(무결성 매니페스트 O6 · `GET /system/crypto` E1)은 다른 카드.
