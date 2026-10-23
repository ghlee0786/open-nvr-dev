# DECISIONS — 카드 c03(K3 · O1 의 kcrypto 부분)

## 1. `kc_module_info()` 에 제품 버전을 넣는 자리와 모양
- options: (a) 셋째 칸 "빌드 식별자" 하나를 `<제품 이름>-<제품 버전>-b<빌드 번호 4자리>-<커밋 앞 12자>` 로 바꾼다(칸 수 5 유지) (b) 칸을 하나 더 늘려 `"kcrypto <버전> <제품 버전> <빌드 식별자> approved-only <strict|dev>"` (c) 괄호 등 다른 표기
- chosen: (a) — 예: `kcrypto 0.1.0 NVR-0.1.0-b0000-337a8743d5b9 approved-only strict`
- why: PRD R17.1 의 형상 문자열 모양(`"kcrypto <버전> <빌드 식별자> approved-only <strict 또는 dev>"`, 공백으로 나뉜 5칸)과 "빌드 식별자는 R21 의 빌드 번호 · 커밋" 을 그대로 지키면서 제품 버전(R21.1 `X.Y.Z` · `bNNNN`)을 넣을 수 있다. 서버 · 화면이 칸 수로 나눠 읽어도 깨지지 않는다. 값은 c01 의 `nvr_buildinfo.h`(`NVR_PRODUCT_NAME` · `NVR_PRODUCT_VERSION` · `NVR_BUILD_NUMBER` · `NVR_GIT_COMMIT`)에서 오고, kcrypto 가 따로 돌리던 `git rev-parse`(`KC_BUILD_ID`)는 없앴다.
- effect: `src/module.cpp` 의 `kc_module_info` 한 곳(snprintf 형식)과 `tests/test_api.cpp` 의 `KcApi.ModuleInfoIdentifiesBuild` 가 이 모양을 안다. 바꾸려면 둘을 같이 고친다. **PRD 변경 필요**(R17.1 형상 식별 줄): "빌드 식별자 = `<제품 이름>-<제품 버전>-b<빌드 번호>-<커밋 12자>`" 를 적는다.

## 2. 서명 값 r · s 가 [1, n-1] 밖일 때의 반환 코드
- options: (a) `KC_ERR_AUTH`(틀린 서명) (b) `KC_ERR_PARAM`(형식 오류)
- chosen: (a). `KC_ERR_PARAM` 은 널 포인터와 공개키 검증 실패(형식 0x04 · 좌표 < p · 곡선 위)만.
- why: FIPS 186-4 6.4.2 는 r · s 범위 밖을 "서명 INVALID" 로 다룬다. 서명은 검증할 대상 데이터라 범위 밖 서명도 "틀린 서명" 이 자연스럽고, 호출자(무결성 매니페스트 검증 R21.8)가 "공개키 · 호출 오류(PARAM)" 와 "서명 불일치(AUTH)" 를 나눠 볼 수 있다. 어느 쪽이든 모듈은 APPROVED 그대로다(PRD R1.2).
- effect: `src/module.cpp` 의 `kc_ecdsa_p256_verify` 와 `EcdsaP256.RejectsSignatureOutOfRange`. 바꾸려면 `kc_ecdsa_p256_verify` 에서 r · s 범위를 먼저 보고 PARAM 을 돌려주면 된다.

## 3. SigVer 시험 벡터 출처
- options: (a) NIST 186-4 SigVer(CAVS 11.2) (b) NIST 186-3 SigVer(CAVS 11.0, pyca/cryptography 저장소가 원문 그대로 둔 사본) (c) 직접 만든 서명
- chosen: (b) `[P-256,SHA-256]` 15개 전부(P 3 · F 12)
- why: 이 PC 에서 NIST 의 zip 을 받는 대신 원문 텍스트 사본을 받을 수 있었고, P-256 · SHA-256 검증 절차는 186-3 과 186-4 가 같다. 받은 벡터를 Python `cryptography` 46.0.5 로 따로 검증해 15개의 P/F 가 모두 원문과 같음을 확인했다.
- effect: `tests/kat_vectors.inc` 의 `kEcdsaP256SigVer` · 자가시험 `katEcdsa`(넷째 벡터) · `tests/cavp/SigVer.*`. 186-4 판으로 바꾸려면 같은 형식으로 표만 갈아 끼운다.

## 4. 시험 벡터 도구(`kcrypto_cavp`)에 SigVer 를 넣을지
- options: (a) 넣는다(`ECDSA-SIGVER`, NIST SigVer 원문 형식) (b) 이번 카드에서는 넣지 않는다
- chosen: (a)
- why: 작업 목록 K3 의 관련 PRD 에 R17.2(시험 벡터 도구 — 검증대상 알고리즘의 요청 → 응답)가 들어 있고, 도구가 이미 다른 모든 알고리즘(ECDH · KBKDF …)을 받는다. 새 검증대상 알고리즘만 빠지면 R17.2 산출물이 모자란다. 코드는 블록 처리 함수 하나다.
- effect: `tools/kcrypto_cavp.cpp` 의 `ecdsaSigVer` · ctest `kcrypto_cavp_SigVer` · `docs/kcmvp/cavp-format.md`. 결과 줄은 `Result = P`/`F` 뿐이고 CAVP 의 괄호 사유는 쓰지 않는다.

## 5. ECDSA 위수(n) 산술을 어디에 두나
- options: (a) `p256.cpp` 의 체 산술(`mul` 등)을 법을 받는 일반형으로 고친다 (b) 새 `src/ecdsa_verify.cpp` 에 위수 n 전용 몽고메리 산술을 두고, `p256.cpp` 에는 점 연산 `linearCombinationX`(u1·G + u2·Q)만 더한다
- chosen: (b)
- why: 작업 목록 K3 가 새 파일 `ecdsa_verify.cpp`(9c20 의 P-256 산술 재사용)를 적었다. `p256.cpp` 의 몽고메리 곱은 p ≡ -1 (mod 2^32) 에 맞춰 줄여 놓은 상수 시간 코드라, 이미 검증된 ECDH 경로를 건드리지 않으려고 점 연산만 재사용했다. 검증 입력은 모두 공개 값이라 n 산술은 상수 시간일 필요가 없다.
- effect: 점 연산은 ECDH 와 같은 `scalarMul` · `addPoints` 를 쓴다(스칼라 곱 두 번 — 추정으로 ECDH 공유 비밀 계산(README 측정 약 0.8 ms)의 두 배 남짓, 따로 재지 않았다). 더 빠른 샤미르 기법이 필요하면 `linearCombinationX` 만 바꾼다.
