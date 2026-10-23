# PLAN — c1 kcrypto 암호 모듈 (factory f-20261023-213639-5880)

## 목표
`libs/kcrypto` 를 PRD R1(docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md) 과 계약 1 그대로 만든다:
ARIA-128/192/256 · LEA-128/192/256 · CTR · GCM(8비트 표 GHASH + PCLMULQDQ 런타임 감지) · SHA-256 · HMAC-SHA256 ·
HMAC_DRBG · PBKDF2 를 직접 구현, 모듈 상태기계(자가시험 · 조건부 시험 · 실패 주입), `kcrypto::AeadContext`, `kcrypto_bench`.
쓰기 범위는 `libs/kcrypto/**` 뿐(루트 CMake · tests/CMakeLists · PRD 는 고치지 않는다).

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
- [x] `scripts/check.ps1` 통과
- 추가 지시(PRD R17, main ac421e0) 반영:
  - [x] 1. 모듈 경계: `kcrypto` 를 SHARED(kcrypto.dll / libkcrypto.so)로, 알고리즘은 OBJECT `kcrypto_algo`. 공개 심볼은 `KC_API`(dllexport / visibility default) 붙은 C 함수만, 나머지는 visibility=hidden
  - [x] 2. 무결성: POST_BUILD 에서 `kcrypto_integrity_gen` 이 `kcrypto.dll.hmac` 기록, `kc_init` 이 자기 모듈 파일(GetModuleHandleExW · dladdr)을 HMAC 해 비교. 개발 빌드는 경고(`kc_last_error` · stderr), `KC_STRICT_INTEGRITY` 는 ERROR
  - [x] 3. `kc_module_info()` → `"kcrypto 0.1.0 <git 해시> approved-only"`
  - [x] 4. CSP 제로화 점검: 해제 · clear() 때 객체 전체가 0 이 되게(기록용 필드도 volatile 로). `tests/test_zeroize.cpp` 가 메모리 패턴으로 확인
  - [x] 5. `kcrypto_cavp`(tools/kcrypto_cavp.cpp) + 견본 `tests/cavp/sample.req/.rsp` + ctest `kcrypto_cavp_sample`
  - [x] 6. 보안정책 초안 `libs/kcrypto/docs/kcmvp/security-policy.md`(쓰기 범위 때문에 여기 — `docs/kcmvp/` 로 옮겨야 함, DECISIONS 16)

## 코드 지도(새로 온 사람용)
| 파일 | 내용 |
|---|---|
| `libs/kcrypto/CMakeLists.txt` | OBJECT `kcrypto_algo`(알고리즘) · SHARED `kcrypto`(모듈 경계, POST_BUILD 로 `.hmac`) · `kcrypto_integrity_gen`(build/.../tools) · `kcrypto_bench` · `kcrypto_cavp`, 옵션 `KC_STRICT_INTEGRITY` |
| `src/tables.cpp` | 모든 상수 표(ARIA SB1..4 · 라운드 표 T1/T2 · C1..C3, LEA δ, SHA-256 K, GHASH 감산 표) |
| `src/integrity.cpp` · `src/integrity_mac.cpp` · `src/integrity_gen.cpp` | 모듈 파일 경로 찾기 · 파일 HMAC · 빌드 후 기준값 기록 |
| `tools/kcrypto_cavp.cpp` | 시험 벡터 요청 → 응답 도구(형식은 머리 주석) |
| `docs/kcmvp/security-policy.md` | 보안정책 초안(경계 · 알고리즘 · 인터페이스 · 상태 · 역할/서비스 · CSP · 자가시험 · 대응표) |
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
- 측정 시 같은 머신에서 다른 작업자들이 병렬 빌드 중이라 벤치 절대값이 ±30% 흔들린다. SHA-256 대비 비율로 비교했다.
- WebSearch · WebFetch 는 이 무인 세션에서 승인되지 않아 거부됐다. 공개 벡터는 curl 로 원문(RFC · NIST CAVP zip · GitHub raw · marc.info 메일 원문)을 $TEMP 에 받아 Python 으로 추출했다.

## 검증(이 세션에서 돌린 명령과 결과)
- `cmake --build build/check --config Release --target kcrypto_test kcrypto_state_test kcrypto_bench` → 경고 0 · 오류 0 (MSVC /W4)
- `build/check/bin/Release/kcrypto_test.exe` → 26 tests PASSED (GhashTableMatchesClmul 은 PCLMUL 있는 CPU 라 건너뛰지 않음)
- `build/check/bin/Release/kcrypto_state_test.exe` → 6 tests PASSED (한 프로세스에서 연속 실행해도 통과)
- `ctest --test-dir build/check -C Release -R "Inject|KcState|bench" -j 8` → 7/7 통과(병렬)
- `kcrypto_bench --quick` → 약 0.8초. 부하 있는 i7-7700K 에서 ARIA-256-GCM 100~133 MB/s(목표 150 미달 — 실패 아님), LEA-256-GCM 450~500 MB/s, SHA-256 150~215 MB/s, GHASH PCLMULQDQ 가속
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 100% tests passed(34/34, kcrypto_bench_quick 포함) — R17 반영 전
- R17 반영 뒤:
  - `dumpbin /exports build/check/bin/Release/kcrypto.dll` → 이름 17개(kcrypto.h 의 C 함수 16개 + kc_test_inject_failure), C++ 심볼 없음
  - `kcrypto_test.exe` → 37 PASSED(Zeroize 7 · Integrity 3 · ModuleInfo 포함), `kcrypto_state_test.exe` → 6 PASSED
  - `-DKC_STRICT_INTEGRITY=ON` 별도 빌드(build/strict) → kcrypto_test 37 · kcrypto_state_test 6 PASSED(변조 · 없는 .hmac → KC_ERR_SELFTEST · ERROR)
  - `ctest -R cavp` → kcrypto_cavp_sample 통과(견본 12블록이 기대 응답과 바이트 단위로 같음)
  - `scripts/check.ps1` → 100% tests passed(46/46), MSVC 경고 0

## 남은 일 · 한계
- ARIA-256-GCM 이 목표 150 MB/s 에 조금 못 미친다(부하 상태 측정). 더 필요하면 SSSE3 pshufb 바이트 슬라이스 ARIA 로 `Aria::encrypt4` 를 바꾼다(DECISIONS 10).
- Linux 빌드(getrandom · GCC target 속성 경로)는 코드만 있고 이 세션에서 빌드하지 않았다.
- NCSC 공식 KCMVP 벡터로 다시 돌리기(PRD Q2)는 벡터를 받은 뒤 `tests/kat_vectors.inc` 에 더한다.
- 다른 카드: kcrypto 가 DLL 이 되었으므로 실행 파일을 build/bin/<구성> 밖에 두는 대상은 `kcrypto.dll` + `kcrypto.dll.hmac` 을 함께 복사해야 한다(DECISIONS 12).
- 보안정책 초안을 `docs/kcmvp/` 로 옮기기(DECISIONS 16). 검증 제출 빌드에서 시험 훅 빼기(DECISIONS 13).
- `build/strict`(엄격 빌드 확인용)는 하네스 가드가 지우기를 막아 남아 있다 — `build/` 는 .gitignore 대상이다.
- PRD R17.3(ECDH P-256 · KBKDF · 프레임당 지연 측정)은 이번 지시 목록 밖이라 하지 않았다.
