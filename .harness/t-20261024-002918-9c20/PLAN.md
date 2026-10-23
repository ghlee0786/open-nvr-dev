# PLAN — PRD R17 kcrypto 마무리(ECDH · KBKDF · DLL 경계 · CAVP 도구 · KCMVP 문서 · 성능)

## 목표
PRD R17(`main` ac421e0 의 PRD R17 절: KCMVP 검증 준비 · 암호 모듈 기반 저장/스트리밍 모듈화) 중 `libs/kcrypto` 와 `docs/kcmvp/` 부분.
기존 `kcrypto.h` C API 계약은 바꾸지 않고 더하기만 한다. 쓰기 범위: `libs/kcrypto/**`, `docs/kcmvp/**`.

1. ECDH P-256(키 설정) · KBKDF(SP 800-108 카운터 모드, HMAC-SHA256) + CAVP KAT + 시동 자가시험 KAT
2. 공유 라이브러리(kcrypto.dll) · `.hmac` 무결성 · `kc_module_info()` 확인, 빠진 것 만들기
3. `kcrypto_cavp`: ARIA/LEA ECB·CTR·GCM, SHA-256, HMAC, HMAC_DRBG, PBKDF2, ECDH, KBKDF — NCSC 형식에 최대한 맞추고 차이는 문서에
4. `docs/kcmvp/` 산출물(한국어): 보안정책 · 인터페이스 명세 · 역할/서비스 · CSP · 자가시험 · 설계-소스 대응표
5. `kcrypto_bench`: ECDH · KBKDF 시간, 1080p 프레임(16 KB · 150 KB) LEA-128-GCM · ARIA-128-GCM 처리 시간(목표 < 0.2 ms)

## 진행
- [x] 기반: 이전 작업 t-20261023-215017-e2aa turn 2(412e5c4)의 R17 판 `libs/kcrypto` 를 되살림(DECISIONS 1) — DLL 경계 · `.hmac` · `kc_module_info` · 제로화 시험 · `kcrypto_cavp` 가 여기서 온다
- [x] `run_cavp.cmake` 가 CRLF/LF 를 맞춘 뒤 비교(이전 통합 실패 원인 제거)
- [x] ECDH P-256: `include/kcrypto/detail/p256.hpp` · `src/p256.cpp`(DECISIONS 2), C API `kc_ecdh_p256_keygen` · `kc_ecdh_p256_shared`(`src/module.cpp`, 쌍 일치 시험 DECISIONS 3, 잘못된 키 = `KC_ERR_PARAM` DECISIONS 4)
- [x] KBKDF: `kbkdfHmacSha256Fixed` · `kbkdfHmacSha256`(`src/hmac.cpp`), C API `kc_kbkdf_hmac_sha256`(DECISIONS 5)
- [x] 시동 KAT: ECDH(CAVP KAS ECC CDH P-256 COUNT 0) · KBKDF(CAVP KDFCTR COUNT 0) — `src/selftest.cpp`
- [x] 시험: `tests/test_ecdh.cpp`(CAVP ECDH 25건 · KBKDF 40건 · C API · 잘못된 키), `tests/kat_vectors.inc` 에 벡터 추가(NIST 원문에서 스크립트로), `test_state.cpp` 의 ERROR 거부 목록에 새 API 3개
- [x] `kcrypto_cavp` 재작성: NIST CAVP 문법(머리 줄 · CAVP 이름 · 파일 이름으로 ALG) + PBKDF2 · ECDH · KBKDF, 결과 줄 NIST 표기(DECISIONS 6). 견본 `tests/cavp/sample.{req,rsp}`(18 블록) · `tests/cavp/HMAC_DRBG.{req,rsp}`(NIST 원문 형식)
- [x] `kcrypto_bench`: ECDH 키 생성 · 공유 비밀 · KBKDF · 프레임 봉인 시간
- [x] `docs/kcmvp/`: README · security-policy · interface-spec · roles-services · csp · self-tests · design-source-map · cavp-format. `libs/kcrypto/docs/kcmvp/security-policy.md` 는 옮기고 지움(DECISIONS 7)
- [x] 전체 `scripts/check.ps1`(아래 "검증")

## 코드 지도(새로 온 사람용)
| 파일 | 내용 |
|---|---|
| `libs/kcrypto/CMakeLists.txt` | OBJECT `kcrypto_algo`(알고리즘, `src/p256.cpp` 포함) · SHARED `kcrypto`(모듈 경계, POST_BUILD 로 `kcrypto.dll.hmac`) · `kcrypto_integrity_gen` · `kcrypto_bench` · `kcrypto_cavp` · 옵션 `KC_STRICT_INTEGRITY` |
| `include/kcrypto/kcrypto.h` | C API — 끝에 ECDH · KBKDF 3개 함수 추가(기존 선언은 그대로) |
| `include/kcrypto/detail/p256.hpp` · `src/p256.cpp` | P-256: 32비트×8 몽고메리 체 연산, RCB 2016 완전 덧셈(a=-3), 4비트 고정 창 스칼라 곱, 공개키 검증 |
| `include/kcrypto/detail/hmac.hpp` · `src/hmac.cpp` | HMAC · PBKDF2 · KBKDF |
| `src/module.cpp` | 상태기계 · C API(새 함수 3개는 `kc_aead_encrypt` 앞) |
| `src/selftest.cpp` | 시동 · 수동 KAT(끝에 KBKDF · ECDH) |
| `tools/kcrypto_cavp.cpp` | 시험 벡터 응답 도구(형식은 머리 주석 · `docs/kcmvp/cavp-format.md`) |
| `tests/test_ecdh.cpp` · `tests/kat_vectors.inc`(`kEcdhP256Cavp` · `kKbkdfCavp`) | ECDH · KBKDF 시험 |
| `tests/cavp/` | CAVP 도구 견본 · `run_cavp.cmake` |
| `docs/kcmvp/` | KCMVP 신청 준비 산출물 — "확인 필요" 표시가 검증 기관에 물어야 할 항목 |

벡터 출처: NIST CAVP `ecccdhtestvectors.zip`(KAS_ECC_CDH_PrimitiveTest.txt), `KBKDF800-108/CounterMode.zip`(KDFCTR_gen.rsp),
`drbgtestvectors.zip`(pr_false/HMAC_DRBG.rsp) — curl 로 csrc.nist.gov 에서 $TEMP 에 받아 Python 으로 옮겼다.

## 발견
- RCB 2016 Algorithm 4 를 기억으로 옮길 때 39단계(`X3 ← t3·X3`)를 `t4` 로 잘못 적어 CAVP KAT 가 전부 틀렸다. 무한원점 + G 를 손으로 계산해 찾았다 — 시동 KAT 가 실제로 잡아냈다.
- 한글 주석이 있는 소스는 `/utf-8` 없이 cl 로 따로 컴파일하면 CP949 로 읽혀 깨진다(빌드 시스템은 루트가 `/utf-8` 을 준다).
- WebSearch 는 이 무인 세션에서 거부된다. NCSC · KISA 페이지도 curl 로 받을 수 없었다(404/400). NIST CSRC 는 curl 로 받을 수 있다.
- 이 작업 브랜치의 PRD 에는 R17 절이 없고 `main`(ac421e0)에 있다.
- 같은 머신의 다른 작업 빌드 때문에 벤치 절대값이 이전 기록의 절반 정도로 나온다.

## 검증(이 세션에서 돌린 명령과 결과)
- `cmake --build build/check --config Release --target kcrypto_test kcrypto_state_test kcrypto_bench kcrypto_cavp` → 오류 0 · `warning C` 0
- `build/check/bin/Release/kcrypto_test.exe` → 42 tests PASSED(EcdhP256 3 · Kbkdf 2 포함), `kcrypto_state_test.exe` → 6 PASSED
- `ctest -R cavp` → `kcrypto_cavp_sample` · `kcrypto_cavp_HMAC_DRBG` 통과
- NIST 원본 전체를 요청 파일로 바꿔 `kcrypto_cavp` 실행 → 응답이 원문과 같음: KAS ECC CDH [P-256] 25 블록 · KDFCTR [HMAC_SHA256/BEFORE_FIXED/32_BITS] 40 블록 · HMAC_DRBG pr_false [SHA-256] 240 블록. CMAC 묶음은 블록마다 `ERROR = 지원하지 않는 매개변수`
- `dumpbin /exports kcrypto.dll` → 20개(`kcrypto.h` C 함수 19 + `kc_test_inject_failure`), C++ 심볼 없음. `kcrypto.dll.hmac` 생성 확인
- `kcrypto_bench --quick`(부하 상태): ECDH 키 생성 3.06 ms · 공유 비밀 1.66 ms · KBKDF 0.004 ms · LEA-128-GCM 16 KB 0.044 ms / 150 KB 0.533 ms · ARIA-128-GCM 16 KB 0.209 ms / 150 KB 1.797 ms
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 빌드 성공(kcrypto DLL 을 링크하는 nvrstore · nvr-server · nvr-export 포함), ctest 315 중 312 통과(비활성 2 `ProcessHelper.*` 는 원래 Disabled). kcrypto 쪽 51개는 모두 통과.
  실패 3건 `RtspClientAuth.CredentialsAndFastReconnectCache` · `RtspClientClose.PublisherStopClosesSession` · `Codecs/RtspClientCodec…/h265` 은 시험 카메라 환경 문제("시험 카메라 /main · /sub 가 20초 안에 준비되지 않았다" · "mediamtx 를 띄우지 못했다") — 같은 PC 에서 다른 작업들이 함께 돌던 부하 때문이다. kcrypto 를 쓰지 않는 RTSP 클라이언트 시험이고, 곧바로 `ctest -R "RtspClientAuth|RtspClientClose|RtspClientCodec"` 로 다시 돌리니 6/6 통과했다.

## 남은 일 · 한계
- 프레임당 < 0.2 ms: 16 KB(4 Mbps 평균 프레임)는 LEA-128-GCM 이 만족, 150 KB I-frame 과 ARIA 는 미달(DECISIONS 8). 필요하면 LEA AVX2 8블록 · ARIA SSSE3 바이트 슬라이스.
- 검증 제출 빌드에서 시험 훅 `kc_test_inject_failure` 를 빼는 옵션은 아직 없다(이전 작업 DECISIONS 13).
- `-DKC_STRICT_INTEGRITY=ON` 빌드는 이번 세션에서 다시 돌리지 않았다(이번 변경은 무결성 코드를 건드리지 않음 — 이전 작업에서 통과).
- Linux 빌드(getrandom · dladdr · visibility)는 코드만 있고 빌드 시험 전.
- PRD R1.3 계약 블록에 새 C API 를 적는 일 · 설치 규칙에서 `.hmac` 함께 복사하기는 다른 작업 몫(DECISIONS 끝 절).
- NCSC 원본 형식 · KCMVP 세부 요구는 `docs/kcmvp/*` 의 "확인 필요" 항목.
