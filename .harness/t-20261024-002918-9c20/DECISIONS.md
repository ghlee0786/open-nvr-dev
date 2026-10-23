# 결정 기록 — R17 kcrypto(ECDH · KBKDF · DLL 경계 · CAVP 도구 · KCMVP 문서)

## 1. 무엇을 기반으로 R17 을 세우나
- options: (a) 지금 `main` 의 정적 라이브러리 판에 DLL 경계 · `.hmac` 무결성 · `kc_module_info` · `kcrypto_cavp` 를 처음부터 다시 만든다 (b) 이전 작업 t-20261023-215017-e2aa turn 2(커밋 412e5c4)의 `libs/kcrypto` R17 판을 되살리고 그 위에 더한다
- chosen: (b) — `git archive 412e5c4 libs/kcrypto | tar -x` 로 되살렸다(지금 `HEAD` 의 `libs/kcrypto` 는 412e5c4 의 부모 0148e93 과 바이트가 같아 충돌이 없다).
- why: 이전 작업(t-20261023-223152-2ba5 DECISIONS 11)이 "R17 을 할 때 412e5c4 를 참고해 다시 올린다"고 남겼고, 그 판은 DLL 내보내기 · 무결성 · 형상 · 제로화 시험까지 검증돼 있었다. 그때 통합에서 실패한 유일한 원인(CRLF 체크아웃에서 `cmake -E compare_files` 바이트 비교)은 `tests/cavp/run_cavp.cmake` 가 줄바꿈을 맞춘 뒤 비교하도록 고쳤다.
- effect: kcrypto 는 `kcrypto.dll` / `libkcrypto.so` 공유 라이브러리이고 `kc_module_info` · `kcrypto.dll.hmac` 이 있다. 다른 모듈(nvrstore · nvr-server · nvr-export)은 C API 와 헤더 전용 `AeadContext` 만 쓰므로 고칠 것이 없다(전체 check 로 확인). 되돌리려면 `CMakeLists.txt` 의 `add_library(kcrypto SHARED …)` 를 STATIC 으로 바꾸면 되지만 R17.1 의 모듈 경계 요구에 어긋난다.

## 2. ECDH P-256 구현 방식
- options: (a) 64비트 limb + `_umul128`/`__int128` (b) 32비트 limb 8개 몽고메리 곱(이식 가능한 표준 C++) (c) NIST 특수 소수 빠른 감산
- chosen: (b) + Renes–Costello–Batina 2016 완전 덧셈 공식(a = −3, 사영 좌표, 두 배도 같은 공식) + 4비트 고정 창 스칼라 곱(16칸 전체를 마스크로 훑어 선택).
- why: MSVC · GCC 에서 같은 코드로 돌고(컴파일러 내장 함수 없음), 완전 공식이라 무한원점 · 두 배 · 같은 점 분기가 없어 비밀 스칼라에 따른 분기 · 메모리 접근이 없다. 체 연산 상수 R² 는 1 을 512번 두 배 하는 constexpr 로 만들어 손으로 옮긴 상수를 줄였다.
- effect: 공유 비밀 약 1.7 ms(부하 있는 i7-7700K). 세션마다 한 번이라 충분하다고 봤다. 더 빠르게 하려면 `src/p256.cpp` 의 `mul` 만 64비트 limb 로 바꾸면 된다.

## 3. ECDH 키 쌍 일치 시험(조건부 시험)의 방법
- options: (a) 곡선 위 검사만 (b) 공개키를 한 번 더 계산해 비교 + 곡선 위 검사 (c) 시험용 상대 키와 키 합의를 한 번 해 보기
- chosen: (b)
- why: SP 800-56A Rev.3 5.6.2.1.4 의 "개인키로 공개키를 다시 계산해 비교" 를 그대로 따른다. (c) 는 비용이 두 배이면서 더 보장하는 것이 없다.
- effect: 키 생성이 스칼라 곱 2번(약 3 ms). 실패하면 ERROR · `KC_ERR_SELFTEST`. KCMVP 가 다른 방식을 요구하면 `src/module.cpp` 의 `kc_ecdh_p256_keygen` 한 곳만 바꾼다(docs/kcmvp/self-tests.md "확인 필요").

## 4. 잘못된 상대 공개키 · 개인키를 받았을 때의 상태
- options: (a) 그 호출만 `KC_ERR_PARAM` (b) 모듈을 ERROR 로
- chosen: (a)
- why: 상대 공개키는 네트워크에서 오는 외부 입력이다. 잘못된 값 하나로 모듈 전체(녹화 암호화 포함)가 멈추면 서비스 거부가 된다. 모듈 자체의 고장(쌍 일치 시험 실패)만 ERROR 로 보낸다.
- effect: `kc_ecdh_p256_shared` 는 검증 실패 시 `out` 을 0 으로 지우고 `KC_ERR_PARAM`.

## 5. KBKDF C API 의 고정 입력 형식
- options: (a) 고정 입력을 통째로 받는 API (b) 목표의 예시 시그니처 그대로 label · context 를 받고 SP 800-108 5절 권고 형식 `Label || 0x00 || Context || [L]_32` 로 조립
- chosen: (b), 카운터는 32비트 빅 엔디언으로 고정 입력 앞(CAVP `CTRLOCATION=BEFORE_FIXED`, `RLEN=32_BITS`). 내부에는 고정 입력을 통째로 받는 `kbkdfHmacSha256Fixed` 를 두어 CAVP 벡터로 시험한다.
- why: 목표가 시그니처를 정했고, CAVP 벡터는 고정 입력을 통째로 주므로 둘 다 필요하다. L 이 32비트 칸에 들어가도록 outlen < 2^29 로 제한했다.
- effect: Media 세션 쪽(다른 카드)은 `kc_kbkdf_hmac_sha256(Z, 32, "…", …, context, …, key, 16|32)` 로 부른다. 형식을 바꾸려면 `src/hmac.cpp` 의 `kbkdfHmacSha256` 만 고친다.

## 6. kcrypto_cavp 형식 — NCSC 원본을 구하지 못했을 때
- options: (a) 이전 판의 자체 형식(`ALG` 줄 필수 · 대문자 이름) 유지 (b) NIST CAVP `.req/.rsp` 문법(머리 줄 `[…]`, CAVP 필드 이름, 파일 이름으로 ALG, 결과 줄 NIST 표기)을 받고 이전 형식도 계속 받는다
- chosen: (b). 결과 줄 이름을 NIST 표기로 바꿨다(`TAG`→`Tag`, `MAC`→`Mac`, `RETURNED`→`ReturnedBits`, `RESULT = FAIL`→`FAIL`), 입력 줄은 고쳐 쓰지 않고 그대로 옮긴다.
- why: WebSearch 가 이 무인 세션에서 거부됐고 NCSC · KISA 페이지도 받을 수 없었다. KCMVP 시험 벡터는 NIST CAVP 와 같은 계열의 "이름 = 값" 블록 형식이라 NIST 문법이 "최대한 맞추는" 가장 가까운 기준이다. NIST 원본 파일 전체(ECDH 25 · KBKDF 40 · HMAC_DRBG 240 블록)로 응답이 원문과 같음을 확인했다.
- effect: 견본 `tests/cavp/sample.rsp` 의 결과 줄 이름이 바뀌었다. NCSC 형식을 받으면 `tools/kcrypto_cavp.cpp` 의 `kAliases` 와 결과 줄 문자열만 고친다. 맞추지 못한 부분은 docs/kcmvp/cavp-format.md 표.

## 7. KCMVP 문서의 위치와 나누는 방법
- options: (a) 보안정책 한 파일에 모두 (b) 목표가 든 산출물마다 파일 하나(`docs/kcmvp/` 아래 README + 7개)
- chosen: (b). 이전 작업이 쓰기 범위 때문에 `libs/kcrypto/docs/kcmvp/security-policy.md` 에 둔 초안은 `docs/kcmvp/security-policy.md` 로 옮기고(내용을 갱신해 다시 씀) 원래 파일은 지웠다.
- why: 목표 4 가 산출물을 따로 나열했고, 검증 신청서 양식도 항목별 문서를 요구한다. 같은 내용이 두 곳에 있으면 어긋난다.
- effect: `docs/kcmvp/README.md` 가 목록 · 형상 · 빌드 방법 · 성능 측정값을 가진다.

## 8. 프레임 지연 목표(< 0.2 ms) 미달을 어떻게 다루나
- options: (a) 측정만 더하고 미달은 표시 (b) 이번에 LEA AVX2 · ARIA 바이트 슬라이스로 최적화
- chosen: (a)
- why: 목표 5 는 "처리 시간을 더한다"이고 이 작업 범위의 성능 요구는 측정이다. 부하 있는 측정에서 LEA-128-GCM 16 KB 는 약 0.044 ms 로 목표 안이고, 150 KB I-frame 은 약 0.53 ms(LEA) · 1.8 ms(ARIA) 로 미달이다. 150 KB 를 0.2 ms 에 하려면 약 750 MB/s 가 필요해 SIMD 재작성이 필요한 별도 작업이다.
- effect: `kcrypto_bench` 가 미달을 "— 미달" 로 표시하고 실패로 보지 않는다(기존 규칙). 목표가 평균인지 최댓값인지는 docs/kcmvp/README.md 에 "확인 필요".

## 9. PBKDF2 시동 KAT
- options: 시동 자가시험에 PBKDF2 KAT 를 더한다 / 더하지 않는다
- chosen: 더하지 않았다(이전 판 그대로).
- why: 목표 1 은 ECDH · KBKDF KAT 를 더하라고만 했다. PBKDF2 는 HMAC-SHA256 KAT 가 덮는 PRF 와 반복 구조뿐이다.
- effect: KCMVP 가 요구하면 `src/selftest.cpp` 에 RFC 7914 §11 벡터(반복 1회)를 더한다 — docs/kcmvp/self-tests.md "확인 필요".

## 다른 카드 · 사람에게 바라는 것(이 작업의 쓰기 범위 밖)
- kcrypto 가 DLL 이 되었다. 지금은 루트 `CMAKE_RUNTIME_OUTPUT_DIRECTORY` 덕에 모든 실행 파일이 `build/bin/<구성>/` 에 모여 고칠 것이 없다. 실행 파일을 다른 곳에 두거나 설치(install) · 배포 패키지를 만드는 대상은 `kcrypto.dll` 과 `kcrypto.dll.hmac` 을 같은 폴더에 함께 복사해야 한다(`$<TARGET_FILE:kcrypto>` · `$<TARGET_FILE:kcrypto>.hmac`).
- PRD R17 절은 `main` 의 ac421e0 에 있고 이 작업 브랜치(HEAD)의 PRD 에는 아직 없다. R17.3 은 "ECDH · KDF 를 kcrypto 에 더한다"고만 하고 함수 이름은 정하지 않았다. 이 작업이 더한 C API(`kc_ecdh_p256_keygen` · `kc_ecdh_p256_shared` · `kc_kbkdf_hmac_sha256`, 그리고 R17.1 의 `kc_module_info`)를 PRD R1.3 계약 코드 블록에 적는 일은 PRD 를 고칠 수 있는 작업이 해야 한다(CLAUDE.md "계약을 바꾸면 PRD 를 같은 커밋에서" — 이 작업은 `docs/prds/` 를 쓸 수 없다).
