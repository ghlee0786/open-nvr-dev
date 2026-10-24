# 자가시험 목록 — kcrypto

시동 자가시험은 `kc_init` 에서, 수동 자가시험은 `kc_selftest`(관리 API)에서 같은 KAT 묶음(`src/selftest.cpp` 의 `runKats`)과
무결성 시험을 돈다. 조건부 시험은 해당 서비스 안에서 돈다. KAT 실패 · 조건부 시험 실패는 ERROR 상태로 가고, 그 뒤 모든 암호
서비스가 `KC_ERR_STATE` 를 돌려준다(`kc_init` 재시도만 허용).

## 시동 · 수동 자가시험

| # | 시험 | 벡터 출처 | 실패 시 |
|---|---|---|---|
| 1 | ARIA-128 · ARIA-256 암호화 · 복호화 KAT | RFC 5794 부록 A.1 · A.3 | ERROR, `KC_ERR_SELFTEST` |
| 2 | LEA-128 · LEA-256 암호화 · 복호화 KAT | KCMVP 검증기준 V3.0(128) · TTAK.KO-12.0223 예제(256) | 같음 |
| 3 | ARIA-256-GCM · LEA-128-GCM 봉인 · 개봉 + 태그 검증 + 변조 태그 거부 | RFC 8269 A.2.2 · KCMVP 검증기준 V3.0 | 같음 |
| 4 | SHA-256 KAT("abc") | FIPS 180-4 예제 | 같음 |
| 5 | HMAC-SHA256 KAT | RFC 4231 Test Case 2 | 같음 |
| 6 | HMAC_DRBG 인스턴스화 · 생성 · 재시드 KAT(2건) | NIST CAVP HMAC_DRBG.rsp [SHA-256] no_reseed COUNT 0 · pr_false COUNT 0 | 같음 |
| 7 | **KBKDF(카운터 모드, HMAC-SHA256) KAT** | NIST CAVP KDFCTR_gen.rsp [PRF=HMAC_SHA256][CTRLOCATION=BEFORE_FIXED][RLEN=32_BITS] COUNT=0 | 같음 |
| 8 | **ECDH P-256 KAT**: 공개키 유도(QIUT = dIUT·G) · 공유 비밀(ZIUT) · 곡선 밖 상대 공개키 거부 | NIST CAVP KAS_ECC_CDH_PrimitiveTest.txt [P-256] COUNT = 0 | 같음 |
| 9 | 무결성 시험: 모듈 파일의 HMAC-SHA256 ↔ `<모듈 파일>.hmac`(빌드 후 단계 `kcrypto_integrity_gen` 이 기록) | — | `KC_STRICT_INTEGRITY` 빌드: ERROR, `KC_ERR_SELFTEST` · 개발 빌드: 경고(`kc_last_error` · stderr) 후 계속 |
| 10 | 엔트로피 시동 건강 시험(1024 표본) | — | ERROR, `KC_ERR_ENTROPY` (`kc_init` 만) |

PBKDF2 는 별도 KAT 가 없다 — 같은 PRF(HMAC-SHA256, #5)와 반복 구조만 쓰므로 #5 로 덮는다고 보았다. KCMVP 가 PBKDF2 전용 KAT 를
요구하면 RFC 7914 §11 벡터(시험 `Pbkdf2Sha256.Rfc7914`)를 시동 시험에 더한다(**확인 필요**). CTR 모드는 GCM KAT(#3) 안에서 돈다.

## 조건부 자가시험

| 시험 | 시점 | 실패 시 |
|---|---|---|
| DRBG 연속 출력 비교(32 B 블록마다 직전 블록과 비교) | `kc_random` · ECDH 개인키 생성 · `kc_init` | ERROR, `KC_ERR_SELFTEST`, 출력 버퍼를 지움 |
| 엔트로피 반복 횟수 시험(경계 6) · 적응 비율 시험(창 512 · 경계 62) — SP 800-90B 4.4 간이판, H = 4 비트/바이트 · α = 2^-20 | 엔트로피를 뽑을 때마다(인스턴스화 · 재시드) | ERROR, `KC_ERR_ENTROPY` |
| **ECDH 키 쌍 일치 시험**(SP 800-56A 5.6.2.1.4): 공개키를 한 번 더 계산해 같은지 + 곡선 위의 점인지 | `kc_ecdh_p256_keygen` 마다 | ERROR, `KC_ERR_SELFTEST`, 출력 버퍼를 지움 |
| ECDH 상대 공개키 검증(SP 800-56A 5.6.2.3.4) | `kc_ecdh_p256_shared` 마다 | 그 호출만 `KC_ERR_PARAM`(상대 입력 오류라 ERROR 로 가지 않음) |
| GCM 태그 검증 | `kc_aead_open` · `kc_aead_decrypt` 마다 | 그 호출만 `KC_ERR_AUTH`, 출력 버퍼를 지움 |

확인 필요: KCMVP 의 조건부 시험 목록에 ECDH 키 쌍 일치 시험이 "재계산 비교" 로 충분한지(서명 키처럼 서명 · 검증 쌍 시험을
요구하는 기준도 있다), 엔트로피 건강 시험을 SP 800-90B 전체(반복 횟수 · 적응 비율의 정식 경계와 시동 시험 표본 수)로 올려야 하는지.

## 실패 주입 · 시험

- 훅 `kc_test_inject_failure(KC_INJECT_SELFTEST_KAT | KC_INJECT_DRBG_REPEAT | KC_INJECT_ENTROPY)`(시험 빌드만). KAT 주입은 위 #1~#8 의
  모든 비교를 틀리게 한다.
- `tests/test_state.cpp`: 주입 3종 × (kc_init 실패 → ERROR → ECDH · KBKDF 포함 전 API `KC_ERR_STATE` → 해제 → 재시도 APPROVED),
  운영 중 DRBG 반복 → ERROR, 수동 자가시험 실패 → ERROR.
- `tests/test_integrity.cpp`: `.hmac` 이 맞을 때 · 변조됐을 때 · 없을 때.
- `tests/test_ecdh.cpp`: CAVP ECDH P-256 25건 · KBKDF 40건, 잘못된 공개키 · 개인키 거부.
