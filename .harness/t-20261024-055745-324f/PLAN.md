# PLAN — 카드 c03: ECDSA P-256 서명 검증 · 모듈 정보 버전(작업 목록 K3 · O1 의 kcrypto 부분), 두 번째 시도

## 목표
명세: PRD = `git show 46f7450:docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md`(R1.1 · R1.2 14번 · R1.3 · R17.1 · R17.2 · R21.1 · R21.8),
작업 목록 = `git show 46f7450:docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md` 의 K3 와 O1(`kc_module_info` 문자열). 쓰기 범위 `libs/kcrypto/**` · `docs/kcmvp/**`.

완료 기준: SigVer 벡터 정상 수락 · 변조 거부 · 곡선 밖 공개키 거부 · 자가시험 15항목 · `kc_selftest_report` 15항목 · `kc_module_info` 에 제품 버전.

## 이번 시도의 배경
- 첫 시도(t-20261024-051440-c42b, 커밋 7ffca70)는 자기 작업 트리에서 check.ps1 338/338 통과였지만, 통합 브랜치에서 1건 실패(337/338)로 되돌려졌다(bd9ec37).
- 실패한 시험은 `MediaServerTest.TicketHelloRejectsForgedExpiredAndOtherCamera`(통합 작업 트리의 `build/check/Testing/Temporary/LastTestsFailed.log` · `LastTest.log` 로 확인). kcrypto 와 무관한 흔들림 — 원인과 고칠 곳은 DECISIONS 6.
- 시작 트리(HEAD = bd9ec37)는 `git diff --stat 337a874 HEAD` 가 비어 있어 첫 시도의 기준과 같다. 그래서 `git diff 337a874 7ffca70 -- libs/kcrypto docs/kcmvp` 를 `git apply` 로 그대로 다시 적용하고 코드를 다시 검토했다.

## 진행
- [x] 실패 원인 조사(DECISIONS 6)
- [x] 첫 시도 변경 다시 적용 · 검토(아래 "코드 지도")
  - `kc_ecdsa_p256_verify(pub[65], hash[32], sig[64])`: APPROVED 아니면 `KC_ERR_STATE`. 널 · 공개키 검증 실패(0x04 · 좌표 < p · 곡선 위) → 그 호출만 `KC_ERR_PARAM`(상태 유지). 틀린 서명 · r, s 범위 밖 → `KC_ERR_AUTH`(DECISIONS 2)
  - 자가시험 14번 `ECDSA-P256`(SigVer 넷째 벡터 수락 · 해시/r 1비트 변조 거부 · 곡선 밖 공개키 거부) → 결과 표 15항목(무결성 마지막)
  - `kc_module_info()` = `"kcrypto 0.1.0 NVR-<제품 버전>-b<NNNN>-<커밋 12자> approved-only <strict|dev>"`(DECISIONS 1)
  - `kcrypto_cavp` 의 `ECDSA-SIGVER` + 견본 `tests/cavp/SigVer.req/.rsp`(DECISIONS 4)
  - 시험 `tests/test_ecdsa.cpp`(CAVP 15건 · 변조 · r/s 범위 · 형식 오류 PARAM + 상태 유지), `test_api.cpp` · `test_state.cpp`(15항목)
  - `docs/kcmvp/` 8개 문서(알고리즘 표 · 인터페이스 · 역할/서비스 · CSP/PSP 표 · 자가시험 · 설계-소스 · CAVP 형식 · README)
- [x] 전체 `scripts/check.ps1`(아래 "검증")

## 코드 지도(새로 온 사람용)
| 파일 | 내용 |
|---|---|
| `libs/kcrypto/include/kcrypto/kcrypto.h` | C API — `kc_ecdsa_p256_verify`(내보내기 22개) |
| `libs/kcrypto/include/kcrypto/detail/p256.hpp` | 모듈 안 P-256 함수 — `ecdsaVerify` · `linearCombinationX` |
| `libs/kcrypto/src/ecdsa_verify.cpp` | 위수 n 산술(CIOS 몽고메리 · 페르마 역원) · `ecdsaVerify`(FIPS 186-4 6.4.2) |
| `libs/kcrypto/src/p256.cpp` | 체 · 점 연산(9c20, 완전 덧셈 공식). 끝에 `linearCombinationX` |
| `libs/kcrypto/src/selftest.cpp` · `src/internal.h` | KAT 표 1~14(`katEcdsa`), `kKatCount = 14` |
| `libs/kcrypto/src/module.cpp` | `kc_module_info`(nvr_buildinfo.h 값으로 처음 부를 때 한 번 만든 정적 문자열) · `kc_ecdsa_p256_verify` |
| `libs/kcrypto/tools/kcrypto_cavp.cpp` | `ecdsaSigVer` 블록 처리 |
| `libs/kcrypto/tests/test_ecdsa.cpp` | ECDSA 시험 |

## 발견한 것
- `nvr_buildinfo` 대상은 `libs/nvrcore` 쪽에서 나중에 정의되지만 `target_link_libraries` 는 생성 단계에서 풀리므로 이름으로 링크하면 된다.
- PRD 변경 필요(R17.1 형상 식별): 빌드 식별자 모양을 적는다(DECISIONS 1). R1.2 표의 `kc_selftest_report` 이름 열에 14번 `ECDSA-P256` 을 적으면 `GET /system/crypto` 의 시험 이름이 계약이 된다.
- 소유 밖 흔들리는 시험 2건(media 티켓의 base64url 마지막 글자 변조) — DECISIONS 6 에 고칠 곳을 적었다.
- 소유 밖 부하 민감 시험 3건(`LiveHub` 2건 · `LiveLatencyP99IsRecorded`)은 다른 작업 트리가 크게 빌드하는 동안 깨지고 부하가 빠지면 통과한다(위 "검증").

## 검증(이 세션에서 돌린 명령 · 결과)
- 첫 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 8, 338 중 335 통과. 실패 3건
  `LiveHub.LateSubscriberStartsWithCachedKeyframe` · `LiveHub.SlowConsumerSkipsToNextIdrWithoutAffectingOthers`(수신 대기 시간 초과) ·
  `MediaServerTest.LiveLatencyP99IsRecorded`(p99 118829 us ≥ 100000). 그때 다른 작업 트리의 빌드(cl 9 · MSBuild 8)로 CPU 100% 였다.
- 다른 빌드가 끝난 뒤 `ctest --test-dir build/check -C Release -R "LiveLatencyP99|LiveHub|TicketHello|MediaTicket"` → 11/11 통과
- `ctest ... -R "kcrypto|Kc|Ecd|Ecdsa|Kbkdf"` → 31/31 통과
- 두 번째 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → **종료 코드 0, `100% tests passed, 0 tests failed out of 338`**
  (Total 253 s, `ProcessHelper.Sleep` · `SpawnAndSleep` 은 원래 Disabled). `EcdsaP256.*` 4건 · `kcrypto_cavp_SigVer` · `KcApi.ModuleInfoIdentifiesBuild` ·
  `KcApi.SelftestReportListsEveryItem` · `KcState.KatFailureNamesFailedItems` · `kcrypto_module_exports` · `kcrypto_module_loaded_by_nvr-server/-export` 통과.
- 이 결과 뒤에는 PLAN 만 고쳤다.

## 남은 일
- 이 카드 범위에서는 없음. 서버 쪽 사용(무결성 매니페스트 O6 · `GET /system/crypto` E1)과 media 티켓 시험 흔들림 수정은 다른 카드.
