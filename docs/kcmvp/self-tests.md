# 자가시험 목록 — kcrypto

시동 자가시험은 `kc_init` 에서, 수동 자가시험은 `kc_selftest`(관리 API)에서 같은 KAT 표(`src/selftest.cpp` 의 `kKats` · `runKats`)와
무결성 시험을 돈다. 조건부 시험은 해당 서비스 안에서 돈다. KAT 실패 · 조건부 시험 실패는 ERROR 상태로 가고, 그 뒤 모든 암호
서비스가 `KC_ERR_STATE` 를 돌려준다(`kc_init` 재시도만 허용).

## 시동 · 수동 자가시험(PRD R1.2 표)

KAT 는 앞 항목이 틀려도 끝까지 모두 돌고, 무결성 시험도 KAT 결과와 관계없이 돈다. 항목별 결과는 모듈 안 표에 남아
`kc_selftest_report(items, cap)` 로 읽는다(`{name, result}`, result 1 통과 · 0 실패 · -1 아직 안 함, 아래 순서 그대로 —
서버의 `GET /system/crypto` 의 `tests`). 틀린 KAT 이름은 모두 `kc_last_error` 사유에 적힌다(예: `자가시험 실패: KAT ARIA-128, LEA-256`).

| PRD # | `kc_selftest_report` 이름 | 시험 | 벡터 출처 | 실패 시 |
|---|---|---|---|---|
| 1 | `ARIA-128` | ARIA-128 블록 암호화 · 복호화 | RFC 5794 부록 A.1 | ERROR, `KC_ERR_SELFTEST` |
| 2 | `ARIA-256` | ARIA-256 블록 암호화 · 복호화 | RFC 5794 부록 A.3 | 같음 |
| 3 | `LEA-128` | LEA-128 블록 암호화 · 복호화 | KCMVP 검증기준 V3.0 | 같음 |
| 4 | `LEA-256` | LEA-256 블록 암호화 · 복호화 | TTAK.KO-12.0223 예제 | 같음 |
| 5 | `ARIA-256-GCM` | 봉인 · 태그 · 개봉 · 변조 태그 거부 | RFC 8269 A.2.2 | 같음 |
| 6 | `LEA-128-GCM` | 같은 항목 | KCMVP 검증기준 V3.0 | 같음 |
| 7 | `SHA-256` | "abc" | FIPS 180-4 예제 | 같음 |
| 8 | `HMAC-SHA256` | | RFC 4231 Test Case 2 | 같음 |
| 9 | `HMAC_DRBG` | 인스턴스화 · 생성(재시드 없음) | NIST CAVP HMAC_DRBG.rsp [SHA-256] no_reseed COUNT 0 | 같음 |
| 10 | `HMAC_DRBG-reseed` | 재시드 포함 | NIST CAVP HMAC_DRBG.rsp [SHA-256] pr_false COUNT 0 | 같음 |
| 11 | `PBKDF2-HMAC-SHA256` | c = 1, dkLen = 64 | RFC 7914 §11 | 같음 |
| 12 | `KBKDF-HMAC-SHA256` | 카운터 모드 | NIST CAVP KDFCTR_gen.rsp [PRF=HMAC_SHA256][CTRLOCATION=BEFORE_FIXED][RLEN=32_BITS] COUNT=0 | 같음 |
| 13 | `ECDH-P256` | 공개키 유도(QIUT = dIUT·G) · 공유 비밀(ZIUT) · 곡선 밖 상대 공개키 거부 | NIST CAVP KAS_ECC_CDH_PrimitiveTest.txt [P-256] COUNT = 0 | 같음 |
| 14 | `ECDSA-P256` | 서명 검증 — 정상 서명 수락 · 해시 1비트 변조 거부 · r 1비트 변조 거부 · 곡선 밖 공개키 거부 | NIST CAVP 186-3ecdsatestvectors SigVer.rsp [P-256,SHA-256] 넷째 벡터(Result = P, Msg 는 SHA-256 으로 해시) | 같음 |
| 15 | `integrity` | 모듈 파일의 HMAC-SHA256 ↔ `<모듈 파일>.hmac`(빌드 후 단계 `kcrypto_integrity_gen`) | 키 `"kcrypto-integrity-v2"` | STRICT(`Release` 구성 · `KC_STRICT_INTEGRITY`): ERROR, `KC_ERR_SELFTEST` · 개발 빌드: 경고(`kc_last_error` · stderr) 후 계속. 결과 표에는 어느 쪽이든 실제 비교 결과(0/1) |
| — | — | 엔트로피 시동 건강 시험(1024 표본) | — | ERROR, `KC_ERR_ENTROPY` (`kc_init` 만, 결과 표 밖) |

CTR 모드는 GCM KAT(5 · 6) 안에서 돈다.

## 조건부 자가시험

| 시험 | 시점 | 실패 시 |
|---|---|---|
| DRBG 연속 출력 비교(32 B 블록마다 직전 블록과 비교) | `kc_random` · ECDH 개인키 생성 · `kc_init` | ERROR, `KC_ERR_SELFTEST`, 출력 버퍼를 지움 |
| 엔트로피 반복 횟수 시험(경계 6) · 적응 비율 시험(창 512 · 경계 62) — SP 800-90B 4.4 간이판, H = 4 비트/바이트 · α = 2^-20 | 엔트로피를 뽑을 때마다(인스턴스화 · 재시드) | ERROR, `KC_ERR_ENTROPY` |
| **ECDH 키 쌍 일치 시험**(SP 800-56A 5.6.2.1.4): 공개키를 한 번 더 계산해 같은지 + 곡선 위의 점인지 | `kc_ecdh_p256_keygen` 마다 | ERROR, `KC_ERR_SELFTEST`, 출력 버퍼를 지움 |
| ECDH 상대 공개키 검증(SP 800-56A 5.6.2.3.4) | `kc_ecdh_p256_shared` 마다 | 그 호출만 `KC_ERR_PARAM`(상대 입력 오류라 ERROR 로 가지 않음) |
| ECDSA 검증 공개키 검증(형식 0x04 · 좌표 < p · 곡선 위) | `kc_ecdsa_p256_verify` 마다 | 그 호출만 `KC_ERR_PARAM`(외부 입력 오류라 ERROR 로 가지 않음). 서명 불일치 · r, s 가 [1, n-1] 밖이면 `KC_ERR_AUTH` |
| GCM 태그 검증 | `kc_aead_open` · `kc_aead_decrypt` 마다 | 그 호출만 `KC_ERR_AUTH`, 출력 버퍼를 지움 |

확인 필요: KCMVP 의 조건부 시험 목록에 ECDH 키 쌍 일치 시험이 "재계산 비교" 로 충분한지(서명 키처럼 서명 · 검증 쌍 시험을
요구하는 기준도 있다), 엔트로피 건강 시험을 SP 800-90B 전체(반복 횟수 · 적응 비율의 정식 경계와 시동 시험 표본 수)로 올려야 하는지.

## 실패 주입 · 시험

- 훅 `kc_test_inject_failure(KC_INJECT_SELFTEST_KAT | KC_INJECT_DRBG_REPEAT | KC_INJECT_ENTROPY)` 는 시험 훅 모듈 `kcrypto_testhooks`
  (`NVR_TEST_HOOKS`)에만 있다. 운영 `kcrypto` 에는 심볼 · 문자열이 없고(ctest `kcrypto_module_exports`), 주입 분기도 상수로 접혀 빠진다.
  KAT 주입은 위 1~14 의 모든 비교를 틀리게 한다(14번은 정상 서명 수락을 틀린 것으로 본다).
- `tests/test_state.cpp`(`kcrypto_testhooks` 링크): 주입 3종 × (kc_init 실패 → ERROR → `kc_aead_new_derived` · ECDH · KBKDF · ECDSA 검증 포함 전 API
  `KC_ERR_STATE` → 해제 → `kc_init` 재호출로 APPROVED), 운영 중 DRBG 반복 → ERROR · 이미 만든 컨텍스트의 seal 도 `KC_ERR_STATE`,
  수동 자가시험 실패 → ERROR, KAT 주입 → 사유에 틀린 항목 이름 · 결과 표의 KAT 14개가 0 · `integrity` 는 1.
- `tests/test_integrity.cpp`: 모듈 사본에서 `.hmac` 이 맞을 때 · 변조됐을 때 · 없을 때, 모듈 파일 1바이트 변조 — STRICT 빌드는 ERROR,
  개발 빌드는 경고.
- `tests/test_ecdh.cpp` · `tests/test_kbkdf.cpp`: CAVP ECDH P-256 25건 · KBKDF 40건, 잘못된 공개키 · 개인키 거부, `kc_aead_new_derived`.
- `tests/test_ecdsa.cpp`: CAVP SigVer [P-256,SHA-256] 15건(P 3 · F 12, 알고리즘 · C API 둘 다), 해시 · 서명 비트 변조 → `KC_ERR_AUTH`,
  r · s = 0 · n · 2^256-1 → `KC_ERR_AUTH`, 널 · 압축 형식 · 좌표 = p · 곡선 밖 · 0 좌표 공개키 → `KC_ERR_PARAM` 이고 상태는 APPROVED 그대로.
- `KcApi.SelftestReportListsEveryItem`: 정상 시동 뒤 15항목 이름 · 순서 · 모두 통과.
