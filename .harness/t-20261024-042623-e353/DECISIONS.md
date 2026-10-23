# 결정 기록 — 카드 c02(작업 목록 K1 · K2: kcrypto 모듈 경계 · KBKDF 파일 키 · 키 사본 제거)

## 1. 자가시험 항목별 결과를 응용에 어떻게 내보내나
- options: (a) 공개 C 함수 `kc_selftest_report` 를 더한다(카드 goal 의 계약 문구) (b) 공개 API 를 늘리지 않고 `kc_last_error` 문자열에만 적는다(작업 목록 K2 의 "공개 API 는 늘리지 않음") (c) C++ 래퍼만
- chosen: (a) `typedef struct { const char* name; int result; } kc_selftest_item;` · `KC_API size_t kc_selftest_report(kc_selftest_item* items, size_t cap)` — 항목 수를 돌려주고 앞 cap 개를 채운다(items == NULL 이면 개수만). result 1 통과 · 0 실패 · -1 아직 안 함. 순서는 PRD R1.2 표, 무결성(`integrity`)이 마지막.
- why: PRD R1.3 에 조회 함수가 없고, `GET /system/crypto` 의 `tests:[{name, ok}]`(R12)를 채우려면 응용이 항목별 결과를 읽어야 한다. 모듈 경계 밖으로는 C 함수만 나가므로(R17.1) 내부 표만으로는 서버가 읽을 수 없다. 카드 goal 이 `kc_selftest_report` 라는 이름을 계약으로 적었다. 문자열 파싱(b)은 계약으로 약하다.
- effect: 운영 DLL 내보내기 21개(= kcrypto.h). K3 가 ECDSA KAT 를 `src/selftest.cpp` 의 `kKats` · `kKatNames` 에 더하면(그리고 `kKatCount` 를 14 로) 항목이 15개가 되고 무결성은 계속 마지막이다. 모양을 바꾸려면 `kcrypto.h` · `src/module.cpp` 의 `kc_selftest_report` 만 고친다. **PRD 변경 필요**(아래).

## 2. 옛 `AeadContext::hmacSha256()` 호출부(libs/nvrstore/src/block.cpp — 소유 밖)를 어떻게 살리나
- options: (a) 같은 이름의 deprecated 자유 함수(카드 goal 의 예시) (b) deprecated 멤버로 남기고, 원 키 없이 그 컨텍스트로 만든 결정적 MAC 을 낸다 (c) 원 키 대신 유도한 MAC 키를 힙 버퍼에 들고 HMAC
- chosen: (b). `out = GCM 태그(nonce = SHA-256("kcrypto-compat-mac" ‖ m)[0..12], AAD = m) ‖ GCM 태그(nonce = 같은 해시[12..24], AAD = m)` — 32바이트.
- why: block.cpp 가 `aead->hmacSha256(h, n, out)` 로 멤버를 부르므로 자유 함수(a)로는 컴파일되지 않는다. (c)는 객체가 여전히 키 자료를 들어 "AeadContext 에 키 바이트 없음" 의 취지에 어긋난다. (b)의 논스는 메시지에서 정해지므로 같은 논스는 같은 입력에만 다시 쓰여 GHASH 키가 드러나지 않고, 레코드 논스(file_id ‖ seq)와 겹칠 확률은 무시할 만하다(96비트).
- effect: 헤더 MAC 값이 옛 빌드(HMAC(DEK))와 달라진다 — 이 변경 전에 쓴 `.nvb` 는 `headerMacOk()` 가 false 가 되어 재생은 경고, `recoverFile` 은 그 파일을 복구하지 않는다(개발 데이터뿐, 카드 S1 이 `.nvb` v2 로 헤더 태그를 파일 키로 바꾼다). 어댑터는 정리 카드(c38)가 지운다. `[[deprecated]]` 라 nvrstore 빌드에 C4996 경고가 난다(/WX 없음).

## 3. 자가시험이 앞 항목에서 틀리면 멈추나
- options: (a) 첫 실패에서 멈춘다(이전 판) (b) KAT 를 모두 돌리고 무결성 시험도 돌린 뒤 판정
- chosen: (b)
- why: 항목별 결과 표(결정 1)가 모든 항목을 보여야 하고, K2 완료 기준이 "실패 항목 이름이 사유에 나옴" 이다. 시동 시간은 KAT 몇 개 차이라 무시할 만하다.
- effect: 사유 문자열은 `자가시험 실패: KAT <이름>, <이름> …`(STRICT 무결성 실패가 겹치면 ` · 무결성 시험: …` 이 붙는다). 개발 빌드의 무결성 불일치도 결과 표에는 0 으로 남는다(상태는 APPROVED + 경고).

## 4. 시험 훅 모듈을 언제 만드나 — `NVR_TEST_HOOKS` 가 아직 정의되지 않은 구성
- options: (a) `if(NVR_TEST_HOOKS)` 만 — 정의 전에는 만들지 않음 (b) 정의되지 않았으면 `NVR_BUILD_TESTS` 를 따른다 (c) kcrypto 가 `option()` 을 따로 선언
- chosen: (b)
- why: 옵션은 c01(cmake/NvrOptions.cmake)이 정의한다(이 작업 범위 밖). 이 브랜치에는 아직 없고, 그대로 두면 상태기계 시험이 빠진다. c01 의 정의는 `option(NVR_TEST_HOOKS … ${NVR_BUILD_TESTS})` 와 같은 기본값이라 합쳐도 동작이 같다. (c)는 같은 옵션을 두 곳에서 선언하게 된다.
- effect: `NVR_TEST_HOOKS=OFF`(release 프리셋)면 `kcrypto_testhooks` · `kcrypto_state_test` 가 만들어지지 않는다.

## 5. `.def` 파일
- options: (a) `.def` 를 더한다 (b) `__declspec(dllexport)` + visibility 만 두고 내보내기 목록을 시험으로 고정한다
- chosen: (b)
- why: 9c20 판에도 `.def` 가 없고, `KC_API` 가 붙은 함수만 내보내진다. ctest `kcrypto_module_exports` 가 `dumpbin /exports` 목록 = 헤더 `KC_API` 함수 목록을 매번 확인하므로 같은 보장을 한 곳(헤더)에서 관리한다.
- effect: 새 C 함수는 헤더에 `KC_API` 로 선언하면 끝. 서수 고정이 필요해지면 `.def` 를 더한다.

## 6. 서버 · nvr-export 가 같은 DLL 을 불러오는지(K1 완료 기준) 시험을 어디에 두나
- options: (a) apps 쪽 시험(소유 밖) (b) kcrypto 시험 폴더에서 최상위 디렉터리 끝으로 미룬(`cmake_language(DEFER DIRECTORY …)`) 등록 — 대상이 있을 때만
- chosen: (b) ctest `kcrypto_module_loaded_by_nvr-server` · `kcrypto_module_loaded_by_nvr-export`(`dumpbin /dependents`, MSVC 만)
- why: 소유 범위 안에서 할 수 있고, apps 가 libs 보다 늦게 add_subdirectory 되므로 미룬 호출이어야 `if(TARGET …)` 가 맞게 판정된다.
- effect: 대상 이름이 바뀌면 `libs/kcrypto/tests/CMakeLists.txt` 의 목록만 고친다.

## 7. 벤치의 프레임 지연을 어느 suite 로 재나
- options: (a) 이전처럼 LEA-128 · ARIA-128 (b) 저장 suite ARIA-256-GCM · LEA-256-GCM(keys.db `suite IN(1,2)`)
- chosen: (b), `--check` 합격선(16 KB p50 ≤ 0.2 ms · 200 KB p99 ≤ 2.5 ms)은 두 suite 모두에 적용
- why: PRD R1.4 의 프레임 지연은 녹화 암호화(R2) 기준이고 저장 기본은 ARIA-256 이다. 128비트 suite 는 저장에 쓰지 않는다.
- effect: `kcrypto_bench` 출력 줄이 바뀌었다(ctest 는 출력만 본다).

## PRD 변경 필요(이 작업은 docs/prds 를 쓸 수 없다)
- **R1.3 계약 블록**: `kc_selftest_item` · `kc_selftest_report(items, cap)` 를 더한다(결정 1). 이름 목록(`ARIA-128` … `ECDH-P256`, K3 뒤 `ECDSA-P256` 자리, 마지막 `integrity`)을 R1.2 표의 열로 적으면 `GET /system/crypto` 의 `tests[].name` 이 계약이 된다. `kc_module_info` 의 주석도 `approved-only <strict 또는 dev>` 로.
- **R1.2**: KAT 실패 시 모든 항목을 돌려 결과 표를 채운다(결정 3)는 문장.
- 작업 목록 K2 의 "공개 API 는 늘리지 않음" 은 위 함수로 바뀌었다.
