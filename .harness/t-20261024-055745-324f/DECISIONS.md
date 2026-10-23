# DECISIONS — 카드 c03(K3 · O1 의 kcrypto 부분), 두 번째 시도

1~5 는 첫 시도(t-20261024-051440-c42b, 커밋 7ffca70)의 결정을 그대로 이어받았다. 코드도 그 커밋의 `libs/kcrypto/**` · `docs/kcmvp/**` 변경을 그대로 다시 적용했다(되돌림 bd9ec37 이전과 같은 내용).

## 1. `kc_module_info()` 에 제품 버전을 넣는 자리와 모양
- options: (a) 셋째 칸 "빌드 식별자" 하나를 `<제품 이름>-<제품 버전>-b<빌드 번호 4자리>-<커밋 앞 12자>` 로 바꾼다(칸 수 5 유지) (b) 칸을 하나 더 늘린다 (c) 괄호 등 다른 표기
- chosen: (a) — 예: `kcrypto 0.1.0 NVR-0.1.0-b0000-337a8743d5b9 approved-only strict`
- why: PRD R17.1 의 형상 문자열 모양(공백으로 나뉜 5칸, 끝은 strict/dev)을 지키면서 제품 버전(R21.1)을 넣을 수 있다. 값은 c01 의 `nvr_buildinfo.h` 에서 오고, kcrypto 가 따로 돌리던 `git rev-parse`(`KC_BUILD_ID`)는 없앴다.
- effect: `src/module.cpp` 의 `kc_module_info` 와 `tests/test_api.cpp` 의 `KcApi.ModuleInfoIdentifiesBuild` 가 이 모양을 안다. 바꾸려면 둘을 같이 고친다. **PRD 변경 필요**(R17.1 형상 식별): 빌드 식별자 = `<제품 이름>-<제품 버전>-b<빌드 번호>-<커밋 12자>` 를 적는다.

## 2. 서명 값 r · s 가 [1, n-1] 밖일 때의 반환 코드
- options: (a) `KC_ERR_AUTH`(틀린 서명) (b) `KC_ERR_PARAM`(형식 오류)
- chosen: (a). `KC_ERR_PARAM` 은 널 포인터와 공개키 검증 실패(형식 0x04 · 좌표 < p · 곡선 위)만.
- why: FIPS 186-4 6.4.2 는 r · s 범위 밖을 "서명 INVALID" 로 다룬다. 호출자(무결성 매니페스트 R21.8)가 호출 오류(PARAM)와 서명 불일치(AUTH)를 나눠 볼 수 있다. 어느 쪽이든 모듈은 APPROVED 그대로다.
- effect: `kc_ecdsa_p256_verify` 와 `EcdsaP256.RejectsSignatureOutOfRange`. 바꾸려면 r · s 범위를 먼저 보고 PARAM 을 돌려주면 된다.

## 3. SigVer 시험 벡터 출처
- options: (a) NIST 186-4 SigVer (b) NIST 186-3 SigVer 원문 사본(pyca/cryptography 저장소) (c) 직접 만든 서명
- chosen: (b) `[P-256,SHA-256]` 15개 전부(P 3 · F 12)
- why: P-256 · SHA-256 검증 절차는 186-3 과 186-4 가 같다. 첫 시도에서 Python `cryptography` 46.0.5 로 15개 P/F 를 따로 확인했다.
- effect: `tests/kat_vectors.inc` 의 `kEcdsaP256SigVer` · 자가시험 `katEcdsa`(넷째 벡터) · `tests/cavp/SigVer.*`. 표만 갈아 끼우면 바뀐다.

## 4. 시험 벡터 도구(`kcrypto_cavp`)에 SigVer 를 넣을지
- options: (a) 넣는다(`ECDSA-SIGVER`) (b) 넣지 않는다
- chosen: (a)
- why: K3 의 관련 PRD 에 R17.2(검증대상 알고리즘마다 요청 → 응답 도구)가 있고, 도구가 이미 다른 알고리즘을 모두 받는다.
- effect: `tools/kcrypto_cavp.cpp` 의 `ecdsaSigVer` · ctest `kcrypto_cavp_SigVer` · `docs/kcmvp/cavp-format.md`.

## 5. ECDSA 위수(n) 산술을 어디에 두나
- options: (a) `p256.cpp` 의 체 산술을 일반형으로 고친다 (b) 새 `src/ecdsa_verify.cpp` 에 위수 n 전용 몽고메리 산술, `p256.cpp` 에는 점 연산 `linearCombinationX` 만 더한다
- chosen: (b)
- why: 작업 목록 K3 가 새 파일 `ecdsa_verify.cpp` 를 적었고, `p256.cpp` 의 상수 시간 몽고메리 곱은 p 전용(p ≡ -1 mod 2^32)이라 검증된 ECDH 경로를 건드리지 않았다. 점 덧셈은 완전 덧셈 공식(RCB 2016)이라 u1·G = u2·Q 같은 경우도 따로 처리할 필요가 없다.
- effect: 스칼라 곱 두 번. 더 빠른 샤미르 기법이 필요하면 `linearCombinationX` 만 바꾼다.

## 6. 첫 시도가 병합 뒤 깨진 시험(`MediaServerTest.TicketHelloRejectsForgedExpiredAndOtherCamera`)을 어떻게 다루나
- options: (a) 소유 밖이라 고치지 않고 원인만 적는다 (b) kcrypto 쪽에서 우회한다
- chosen: (a)
- why: 통합 작업 트리(`.harness-worktrees/f-20261024-041346-92f1-int/build/check/Testing/Temporary/LastTest.log`)를 보면 실패는 `media_server_test.cpp:473` — 넷 중 첫째(`tamperLastChar` 서명 위조)가 거절되지 않았다. 원인은 kcrypto 가 아니라 시험 · 디코더: 티켓 서명(HMAC 32바이트)은 base64url 43글자라 마지막 글자의 아래 2비트는 버려지는데, `nvr::base64Decode`(`libs/nvrcore/src/encoding.cpp`)가 남는 비트를 검사하지 않는다. 원래 마지막 글자가 `A` 이면(확률 1/16) `tamperLastChar` 가 `B` 로 바꿔도 같은 바이트로 풀려 서명이 맞는다. 시간(`now`)에 따라 서명이 바뀌므로 약 6% 확률로 흔들린다. 같은 시험 파일의 `MediaTicket.IssueVerifyRoundTripAndErrors` 도 같은 확률로 흔들린다. c03 변경과 같은 코드(337a874 + c03)가 첫 시도 작업 트리에서는 338/338 통과였다.
- effect: 이 카드는 그대로 다시 낸다. **고쳐야 할 곳(소유 카드에 넘김)**: `apps/nvr-server/tests/media/media_server_test.cpp` 의 `tamperLastChar` 가 마지막 글자 대신 서명 중간 글자(예: `s[s.size() - 2]`)를 바꾸거나, `apps/nvr-server/src/media/ticket.cpp` 의 `unb64url` 이 정규형이 아닌 마지막 글자(남는 비트 ≠ 0)를 `malformed` 로 거절하게 한다(후자가 안전 — 같은 티켓의 다른 문자열 표기를 막는다).
