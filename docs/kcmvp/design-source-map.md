# 설계 – 소스 대응표 — kcrypto

경로는 `libs/kcrypto/` 기준이다.

| 설계 요소 | 소스 · 함수 | 시험 |
|---|---|---|
| 모듈 경계 · 공개 심볼 | `CMakeLists.txt`(`kcrypto_add_module` → `kcrypto` SHARED · `kcrypto_algo` OBJECT · visibility hidden) · `include/kcrypto/kcrypto.h` 의 `KC_API` | ctest `kcrypto_module_exports`(`tests/check_module.cmake`: `dumpbin /exports` = 헤더 함수 22개, 시험 훅 문자열 없음) |
| 같은 모듈을 쓰는 실행 파일 | `kcrypto.dll` 하나를 nvr-server · nvr-export 가 동적으로 불러온다 | ctest `kcrypto_module_loaded_by_nvr-server` · `…_nvr-export`(`dumpbin /dependents`) |
| 시험 훅 분리 | `CMakeLists.txt`: `kcrypto_testhooks`(같은 소스 + `NVR_TEST_HOOKS`, 다른 DLL 이름) · `include/kcrypto/kcrypto_test.h` · `src/internal.h`: `injected()`(운영 빌드는 상수 0) | `kcrypto_module_exports` · `tests/test_state.cpp` |
| STRICT 무결성 | `CMakeLists.txt`: `KC_STRICT_GENEX`(`Release` 또는 `KC_STRICT_INTEGRITY=ON`) · `src/module.cpp`: `integrityPasses` | `Integrity.*` |
| 형상 식별 | `src/module.cpp`: `kc_module_info`(빌드 식별자 = `nvr_buildinfo.h` 의 제품 이름 · 버전 · 빌드 번호 · 커밋, 끝에 `strict` · `dev`) · `CMakeLists.txt`: `_kc_version` · `nvr_buildinfo` 링크 | `KcApi.ModuleInfoIdentifiesBuild` |
| 자가시험 항목별 결과 | `src/selftest.cpp`: `kKats` · `kKatNames` · `runKats` · `src/module.cpp`: `g_selftest` · `selftestPasses` · `kc_selftest_report` | `KcApi.SelftestReportListsEveryItem` · `KcState.KatFailureNamesFailedItems` |
| 상태기계 | `src/module.cpp`: `g_state` · `kc_init` · `kc_selftest` · `enterError` · `approved` | `tests/test_state.cpp` |
| 시동 · 수동 KAT | `src/selftest.cpp`: `runKats` · `blockKat` · `gcmKat` · `drbgKat` · `kat*`(항목마다 하나) | `tests/test_state.cpp`(주입) |
| 무결성 시험 | `src/integrity.cpp`: `integrityMatches` · `modulePath` · `src/integrity_mac.cpp`: `fileHmacSha256` · `src/integrity_gen.cpp`(빌드 후 단계) | `tests/test_integrity.cpp` |
| 엔트로피 · 건강 시험 | `src/entropy.cpp`: `osRandom` · `healthFeed` · `entropyStartup` · `entropyGet` | `Inject/InitFailure.*/Entropy` |
| 운영 DRBG · 연속 시험 · 재시드 | `src/module.cpp`: `seedDrbg` · `drbgOutput` · `continuousOk` · `kc_random` | `KcApi.RandomProducesDistinctOutput` · `tests/test_state.cpp` |
| ARIA | `src/aria.cpp`: `Aria::setKey` · `encryptBlock` · `decryptBlock` · `encrypt4`(2블록씩 엮음) · 표 `src/tables.cpp` | `tests/test_aria.cpp` |
| LEA | `src/lea.cpp`: `Lea::setKey` · `encryptBlock` · `decryptBlock` · `encrypt4`(SSE2) | `tests/test_lea.cpp` |
| CTR · GCM | `include/kcrypto/detail/gcm.hpp`: `ctrXor` · `Gcm::seal` · `Gcm::open` · `src/ghash.cpp`(8비트 표 · PCLMULQDQ) | `tests/test_gcm.cpp` |
| SHA-256 | `src/sha256.cpp`: `Sha256` | `tests/test_hash.cpp` |
| HMAC-SHA256 · PBKDF2 | `src/hmac.cpp`: `Hmac` · `pbkdf2Sha256` | `tests/test_hash.cpp` |
| HMAC_DRBG | `src/hmac_drbg.cpp`: `HmacDrbg` | `tests/test_drbg.cpp` |
| ECDH P-256 체 연산 | `src/p256.cpp`: `mul`(몽고메리 CIOS) · `add` · `sub` · `inv`(페르마) · `computeR2` | `tests/test_ecdh.cpp` |
| ECDH P-256 점 연산 · 스칼라 곱 | `src/p256.cpp`: `addPoints`(RCB 2016 완전 공식) · `scalarMul`(4비트 고정 창 · 마스크 선택) · `toAffine` | `EcdhP256.CavpCdhPrimitive` |
| ECDH 키 검증 | `src/p256.cpp`: `validPrivateKey` · `validPublicKey` · `onCurve` | `EcdhP256.RejectsInvalidKeys` |
| ECDH 서비스 · 쌍 일치 시험 | `src/module.cpp`: `kc_ecdh_p256_keygen` · `kc_ecdh_p256_shared` | `EcdhP256.CApiAgreesAndMatchesCavp` |
| ECDSA 검증 위수 산술 | `src/ecdsa_verify.cpp`: `mul`(위수 n 의 몽고메리 CIOS) · `invMont`(페르마) · `reduceOnce` · `inRange` | `EcdsaP256.CavpSigVer` |
| ECDSA 검증 절차 · 점 연산 | `src/ecdsa_verify.cpp`: `ecdsaVerify`(FIPS 186-4 6.4.2) · `src/p256.cpp`: `linearCombinationX`(u1·G + u2·Q) · `validPublicKey` | `EcdsaP256.CavpSigVer` · `EcdsaP256.RejectsSignatureOutOfRange` |
| ECDSA 서비스 · 자가시험 | `src/module.cpp`: `kc_ecdsa_p256_verify`(형식 오류 `KC_ERR_PARAM` · 틀린 서명 `KC_ERR_AUTH`) · `src/selftest.cpp`: `katEcdsa` | `EcdsaP256.CApiAcceptsValidAndRejectsTampered` · `EcdsaP256.FormatErrorsAreParamAndKeepState` |
| KBKDF | `src/hmac.cpp`: `kbkdfHmacSha256Fixed` · `kbkdfHmacSha256` · `src/module.cpp`: `kc_kbkdf_hmac_sha256` | `Kbkdf.CavpCounterHmacSha256` · `Kbkdf.CApiFixedInputLayout` |
| 파일 키 컨텍스트 | `src/module.cpp`: `kc_aead_new_derived` · `newAead` · `include/kcrypto/aead_context.hpp`: `AeadContext::derived` | `Kbkdf.AeadNewDerived*` · `Kbkdf.AeadContextDerivedMatchesCApi` |
| 호출자 쪽 키 보관 | `include/kcrypto/aead_context.hpp`(키 사본 없음) · `include/kcrypto/secret_bytes.hpp`(`SecretBytes`) | `AeadContext.HoldsNoKeyBytes` · `tests/test_secret_bytes.cpp` |
| AEAD 서비스 · 컨텍스트 | `src/module.cpp`: `kc_aead_new` · `kc_aead_seal` · `kc_aead_open` · `kc_aead_free` · `kc_aead_encrypt` · `kc_aead_decrypt` | `tests/test_gcm.cpp` · `tests/test_api.cpp` |
| 제로화 | `src/secure_zero.cpp`: `kcrypto::secureZero` · 각 클래스 `clear()` · `kc_secure_zero` | `tests/test_zeroize.cpp` |
| 실패 주입 훅(`kcrypto_testhooks` 만) | `include/kcrypto/kcrypto_test.h` · `src/module.cpp`: `kc_test_inject_failure`(`#ifdef NVR_TEST_HOOKS`) | `tests/test_state.cpp` |
| 시험 벡터 응답 도구 | `tools/kcrypto_cavp.cpp` | ctest `kcrypto_cavp_sample` · `kcrypto_cavp_HMAC_DRBG` · `kcrypto_cavp_SigVer`(`tests/cavp/`) |
| 성능 측정 | `bench/kcrypto_bench.cpp`(첫 줄 CPU · 클럭 · 구현 경로, MB/s · µs/KB, 16 KB p50 · 200 KB p99, `--check` = R1.4 합격선) | ctest `kcrypto_bench_quick` |
