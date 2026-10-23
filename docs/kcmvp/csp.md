# 핵심보안매개변수(CSP) · 공개 보안 매개변수(PSP) — kcrypto

모듈은 키를 영구 저장하지 않는다. 아래 "저장"은 모듈 메모리 안에 머무는 위치와 기간이다. 제로화는 모두 `kcrypto::secureZero`
(volatile 바이트 쓰기 — 최적화가 없애지 못한다, `src/secure_zero.cpp`)로 하고, C API 로는 `kc_secure_zero` 로 내보낸다.

## CSP

| CSP | 생성 | 모듈 안 저장 | 사용 | 입출력 | 제로화 |
|---|---|---|---|---|---|
| AEAD 키(KEK 등 호출자가 넣는 키) | 호출자: `kc_random` 등 | 컨텍스트(`kc_aead_ctx`)의 키 스케줄 · GHASH 표(H) — 컨텍스트 수명 동안 | ARIA/LEA-GCM 봉인 · 개봉 | 평문 입력(`kc_aead_new` · `kc_aead_encrypt/decrypt`) | `kc_aead_free`(Gcm · Aria · Lea · Ghash 의 `clear()` · 소멸자). 일회성 `kc_aead_encrypt/decrypt` 는 호출 끝에 해제 |
| HMAC 키 | 호출자 입력 | 호출 동안 ipad · opad 흡수 상태(`Hmac`) | HMAC-SHA256 · PBKDF2 · KBKDF 의 PRF | 입력 | `Hmac` 소멸자(`clear()`), 키 패딩 버퍼는 `setKey` 끝에 지움 |
| 비밀번호(패스프레이즈) | 호출자 입력 | 호출 동안 HMAC 상태 | PBKDF2 | 입력 | 호출 끝(`Hmac` 소멸자) |
| PBKDF2 유도 키(KWK) | `kc_pbkdf2_sha256` | 호출 동안 U · T 버퍼 | KEK 감싸기(호출자) | 출력 → 호출자 | 내부 U · T 는 호출 끝에 지움, 호출자 사본은 `kc_secure_zero` |
| ECDH P-256 개인키 d | `kc_ecdh_p256_keygen`: HMAC_DRBG 32 B, [1, n-1] 밖이면 다시 뽑음 | 호출 동안 지역 버퍼 · 스칼라 곱 창 표 | 공개키 계산 · 공유 비밀 계산 | 출력(`priv`) · 입력(`kc_ecdh_p256_shared`) | 생성 함수 끝에 지역 사본을 지움, 스칼라 곱의 창 표 · 선택 점은 끝에 지움. 호출자 사본은 `kc_secure_zero`(호출자 책임) |
| ECDH 공유 비밀 Z | `kc_ecdh_p256_shared` | 호출 동안 결과 점 · 좌표 | KBKDF 키 유도 키 | 출력(`out[32]`) | 결과 점 · 아핀 좌표를 호출 끝에 지움. 실패 시 `out` 을 0 으로. 호출자 사본은 `kc_secure_zero` |
| KBKDF 유도 키 | `kc_kbkdf_hmac_sha256` | 호출 동안 PRF 출력 버퍼 · 고정 입력 | 용도별 하위 키(1단계 응용 사용처 없음) | 출력 → 호출자 | PRF 출력 · 고정 입력 버퍼를 호출 끝에 지움. 호출자 사본은 `kc_secure_zero` |
| 파일 키(`.nvb` 하나, PRD R2.2) | `kc_aead_new_derived`: KBKDF(DEK, label `"nvr-rec-file/2"`, context), suite 길이 | 유도 직후 함수 안 지역 버퍼(32 B) → 키 스케줄 · GHASH 표를 만든 즉시 버퍼를 지운다. 그 뒤로는 컨텍스트의 키 스케줄로만 | 레코드 AEAD · 헤더 태그 | **없음**(모듈 밖으로 나가지 않는다 — 필요하면 DEK 로 다시 유도) | 지역 버퍼는 `setKey` 직후, 키 스케줄은 `kc_aead_free`(파일 닫기 · 리더 해제) |
| 운영 DRBG 상태(K · V · 재시드 카운터) | `kc_init`: OS 엔트로피 32 B + 논스 16 B + 개인화 문자열로 인스턴스화, 2^16 생성 호출마다 재시드 | 모듈 전역 `g_drbg` | `kc_random` · ECDH 개인키 생성 | 출력 없음 | ERROR 진입 · `kc_init` 재시작 · 프로세스 종료(소멸자) |
| DRBG 시드(엔트로피 · 논스) | BCryptGenRandom / getrandom | 지역 버퍼 | 인스턴스화 · 재시드 | 출력 없음 | 사용 직후 |
| DRBG 생성 버퍼 · 연속 시험 기준 블록 | 생성 중 | 지역 버퍼(1 KiB) · 모듈 전역 32 B | 출력 · 연속 출력 비교 | 출력은 `kc_random` | 생성 버퍼는 호출 끝, 기준 블록은 ERROR 진입 때 |
| 중간값(라운드 상태 · 키스트림 · 카운터 · 기대 태그 · 몽고메리 곱 누산기) | 연산 중 | 지역 버퍼 | — | — | 블록 · 호출 끝 |

## 모듈 밖에서 키를 드는 곳(호출자 — 경계 밖)

모듈은 키를 받는 API 와 파일 키를 모듈 안에서 유도하는 API 를 줄 뿐이고, 평문 키를 드는 아래 자리는 호출자 코드다. 전체 CSP 표
(KWK · KEK · DEK · 노드 키 · TLS 키 · 세션 토큰 등 저장 · 세션 · 전송 전부)는 PRD R17.2 의 "CSP 표 초안" 이 기준이다.

| 자리 | 드는 것 | 보호 · 제로화 |
|---|---|---|
| `kcrypto::AeadContext`(`aead_context.hpp`) | **키 바이트 없음** — `kc_aead_ctx*` 와 suite 만(시험 `AeadContext.HoldsNoKeyBytes`: sizeof · 객체 메모리에 키 조각 없음) | 소멸 · 이동 대입 때 `kc_aead_free` |
| `kcrypto::SecretBytes`(`secret_bytes.hpp`) | 모듈 밖 평문 키(KeyRing 의 DEK · KEK 를 푸는 동안 등, PRD R1.5) | 페이지 단위 할당 + `VirtualLock`/`mlock`(스왑 방지), 복사 금지 · 이동만, 소멸 때 `kc_secure_zero` 후 잠금 해제 |
| 호출자 지역 버퍼 | `kc_aead_new` · `kc_hmac_sha256` · `kc_kbkdf_hmac_sha256` 등에 넘긴 평문 키 | 호출 직후 `kc_secure_zero`(PRD R1.3) |

옛 `AeadContext` 는 원 키 사본(`key_[32]`)을 들고 `hmacSha256()` 으로 그 키를 HMAC 키로도 썼다(키 하나에 용도 둘). 카드 K2 에서 사본을
없앴고, `hmacSha256()` 은 옛 `.nvb` 헤더 MAC 호출부가 컴파일되도록 남긴 `[[deprecated]]` 어댑터다 — 원 키 대신 그 컨텍스트의 GCM 태그로
만든 결정적 MAC 을 내며(값이 옛 HMAC 과 다르다), 헤더 태그를 파일 키로 바꾸는 카드(S1) 뒤 정리 카드가 지운다.

## 공개 보안 매개변수(PSP)

| PSP | 생성 | 사용 | 입출력 | 비고 |
|---|---|---|---|---|
| ECDH 공개키(자기 것) | `kc_ecdh_p256_keygen`: d·G | 상대에게 보냄 | 출력 `pub[65]` | 생성 직후 쌍 일치 시험 |
| ECDH 상대 공개키 | 상대 | 공유 비밀 계산 | 입력 `peer_pub[65]` | SP 800-56A 5.6.2.3.4 부분 검증(형식 · 좌표 < p · 곡선 위). P-256 은 보조인수 1 이라 위수 검사 불필요 |
| ECDSA 검증 공개키 | 출시 빌드 머신의 서명 키에서(모듈 밖). 서버는 실행 파일에 내장(PRD R21.8) | 서명 검증 | 입력 `pub[65]` | 호출마다 형식 · 좌표 < p · 곡선 위 검사(틀리면 `KC_ERR_PARAM`). 보조인수 1 이라 위수 검사 불필요 |
| ECDSA 서명 · 해시 | 서명: 모듈 밖 도구 · 해시: 호출자(`kc_sha256` 등) | 서명 검증 | 입력 `sig[64]` · `hash[32]` | r, s 가 [1, n-1] 밖이면 틀린 서명(`KC_ERR_AUTH`). 검증 중간값(s^-1 · u1 · u2 · 점)은 공개 값에서만 나와 지우지 않는다 |
| 무결성 키 · 기준값 | 소스의 고정 키 `"kcrypto-integrity-v2"`(PRD R17.1) · 빌드 후 단계 | 무결성 시험 | `.hmac` 파일 | 비밀 아님(위 · 변조 탐지용) |
| GCM 논스 | 호출자(`kc_random` 또는 파일 id · 순번) | AEAD | 입력 | 같은 키에서 재사용 금지는 호출자 책임 |

## 한계 · 확인 필요

- 해제 때는 비밀이 아닌 기록용 필드(라운드 수 · 길이 · 카운터)까지 지워 객체 메모리가 전부 0 이 된다(`tests/test_zeroize.cpp`).
- 컴파일러가 레지스터 · 스택 임시값으로 옮긴 사본(SHA-256 압축 함수의 작업 변수, P-256 점 덧셈의 지역 체 원소 등)은 함수가
  명시적으로 지우지 않는다. 다음 호출이 덮어쓴다. KCMVP 가 이 수준의 제로화를 요구하는지 **확인 필요**.
- 호출자에게 넘긴 키 사본(ECDH 개인키 · 공유 비밀 · 유도 키)의 제로화는 호출자 책임이다(`kc_secure_zero`).
- 제로화 절차를 운영자가 명시적으로 부르는 "제로화 서비스"(예: 모든 CSP 일괄 삭제)가 필요한지 **확인 필요** — 지금은
  `kc_aead_free` · ERROR 진입 · 프로세스 종료로 지운다.
