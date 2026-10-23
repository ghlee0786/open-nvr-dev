# 인터페이스 명세 — kcrypto

모듈의 논리 인터페이스는 `kcrypto.h` 의 C 함수 인자 · 반환값이다(물리 포트 없음). KCMVP 의 네 가지 분류로 나눈다.

| 분류 | 뜻 |
|---|---|
| 데이터 입력 | 모듈이 처리할 데이터(평문 · 암호문 · 메시지 · 상대 공개키 등) |
| 데이터 출력 | 처리 결과(암호문 · 평문 · 태그 · 해시 · 난수 · 공개키 · 유도 키) |
| 제어 입력 | 동작을 정하는 값 — 서비스 선택(함수 호출 자체), 알고리즘 선택, 키 · 논스 · 길이 · 반복 횟수 |
| 상태 출력 | 모듈 상태 · 결과 코드 · 오류 사유 · 형상 정보 |

키(CSP)를 넣는 인자는 데이터 입력과 따로 "제어 입력(CSP 입력)"으로 표시했다. KCMVP 가 키 입력을 별도 범주로 적게 하면 이 표시를
그대로 옮긴다(**확인 필요**).

## 함수별 분류

| 함수 | 데이터 입력 | 데이터 출력 | 제어 입력 | 상태 출력 |
|---|---|---|---|---|
| `kc_init()` | — | — | 호출(초기화 · 시동 자가시험) | `kc_rc` |
| `kc_get_state()` | — | — | 호출 | `kc_state` |
| `kc_last_error()` | — | — | 호출 | 사유 문자열 |
| `kc_selftest()` | — | — | 호출(수동 자가시험) | `kc_rc` |
| `kc_module_info()` | — | — | 호출 | 형상 문자열(끝에 `strict` · `dev`) |
| `kc_selftest_report(items, cap)` | — | — | `cap` | 항목 수 · `items[]` 자가시험 항목별 `{name, result}` |
| `kc_random(out, n)` | — | `out[n]` 난수 | `n` | `kc_rc` |
| `kc_sha256(m, n, out)` | `m[n]` | `out[32]` | `n` | `kc_rc` |
| `kc_hmac_sha256(k, kn, m, n, out)` | `m[n]` | `out[32]` | `k[kn]`(CSP 입력) · `kn` · `n` | `kc_rc` |
| `kc_pbkdf2_sha256(pw, pwn, salt, sn, iter, out, outn)` | `salt[sn]` | `out[outn]`(유도 키, CSP 출력) | `pw[pwn]`(CSP 입력) · `iter` · `outn` | `kc_rc` |
| `kc_aead_encrypt(s, key, nonce, aad, aadn, in, n, out, tag)` | `aad` · `in` | `out` · `tag[16]` | `s` · `key`(CSP 입력) · `nonce[12]` · 길이 | `kc_rc` |
| `kc_aead_decrypt(s, key, nonce, aad, aadn, in, n, out, tag)` | `aad` · `in` · `tag[16]` | `out` | `s` · `key`(CSP 입력) · `nonce[12]` · 길이 | `kc_rc`(`KC_ERR_AUTH` = 태그 불일치) |
| `kc_aead_new(s, key, ctx)` | — | `*ctx`(불투명 핸들) | `s` · `key`(CSP 입력) | `kc_rc` |
| `kc_aead_seal(ctx, nonce, aad, aadn, in, n, out, tag)` | `aad` · `in` | `out` · `tag[16]` | `ctx` · `nonce[12]` · 길이 | `kc_rc` |
| `kc_aead_open(ctx, nonce, aad, aadn, in, n, out, tag)` | `aad` · `in` · `tag[16]` | `out` | `ctx` · `nonce[12]` · 길이 | `kc_rc` |
| `kc_aead_free(ctx)` | — | — | `ctx`(제로화 · 해제) | — |
| `kc_secure_zero(p, n)` | — | — | `p` · `n`(호출자 버퍼 제로화) | — |
| `kc_ecdh_p256_keygen(priv, pub)` | — | `priv[32]`(CSP 출력) · `pub[65]` | 호출 | `kc_rc` |
| `kc_ecdh_p256_shared(priv, peer_pub, out)` | `peer_pub[65]` | `out[32]`(공유 비밀, CSP 출력) | `priv[32]`(CSP 입력) | `kc_rc`(`KC_ERR_PARAM` = 공개키 · 개인키 검증 실패) |
| `kc_kbkdf_hmac_sha256(key, keylen, label, labellen, context, ctxlen, out, outlen)` | `label` · `context` | `out[outlen]`(유도 키, CSP 출력) | `key`(CSP 입력) · 길이(1 ≤ outlen < 2^29) | `kc_rc` |
| `kc_aead_new_derived(s, kdk, kdkn, label, ln, context, cn, ctx)` | `label` · `context` | `*ctx`(불투명 핸들 — 유도한 파일 키는 출력하지 않음) | `s` · `kdk`(CSP 입력) · 길이 | `kc_rc` |
| `kc_ecdsa_p256_verify(pub, hash, sig)` | `pub[65]` · `hash[32]` · `sig[64]`(모두 공개 값) | — | 호출 | `kc_rc`(`KC_OK` = 맞는 서명, `KC_ERR_AUTH` = 틀린 서명 · r, s 범위 밖, `KC_ERR_PARAM` = 널 · 공개키 형식 · 범위 · 곡선 밖 — 모듈 상태는 그대로) |

시험 훅 모듈 `kcrypto_testhooks`(다른 DLL 이름, `NVR_TEST_HOOKS`) 전용: `kc_test_inject_failure(what)` — 제어 입력(실패 주입).
운영 모듈 `kcrypto` 에는 이 함수가 없다.

## 상태 출력 값

| `kc_rc` | 뜻 |
|---|---|
| `KC_OK`(0) | 성공 |
| `KC_ERR_STATE`(-1) | APPROVED 가 아니라 거부 |
| `KC_ERR_PARAM`(-2) | 인자 오류(널 포인터 · 길이 · 알 수 없는 suite · 범위 밖 개인키 · 검증 실패한 공개키) |
| `KC_ERR_AUTH`(-3) | GCM 태그 불일치 — 출력 버퍼는 0 으로 지운다 |
| `KC_ERR_SELFTEST`(-4) | 자가시험 · 조건부 시험(DRBG 연속 출력 · ECDH 쌍 일치) 실패 → ERROR |
| `KC_ERR_ENTROPY`(-5) | 엔트로피 소스 · 건강 시험 실패 → ERROR |

| `kc_state` | 뜻 |
|---|---|
| `KC_STATE_POWER_OFF`(0) | `kc_init` 전 |
| `KC_STATE_SELF_TEST`(1) | 시동 자가시험 중 |
| `KC_STATE_APPROVED`(2) | 검증대상 서비스 제공 |
| `KC_STATE_ERROR`(3) | 모든 암호 서비스 거부, `kc_init` 재시도만 |

## 데이터 형식

- 공개키: 비압축 형식 `0x04 || x || y`(SEC 1 2.3.3, 65 B). 다른 형식(압축 0x02/0x03 · 무한원점 0x00)은 `KC_ERR_PARAM`.
- 개인키 · 공유 비밀 · 좌표: 빅 엔디언 32 B. 공유 비밀 Z 는 SP 800-56A 5.7.1.2 의 x 좌표.
- KBKDF 고정 입력: `label || 0x00 || context || [L]_32`(L = outlen × 8, 빅 엔디언), 카운터 `[i]_32` 를 고정 입력 앞에 둔다(SP 800-108 4.1).
- AEAD: 논스 12 B · 태그 16 B 고정, 평문 상한 2^36 − 32 B(SP 800-38D).
