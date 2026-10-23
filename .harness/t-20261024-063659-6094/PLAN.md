# c07 — keys.db · KeyStore(KWK 공급자) · KeyRing · 교체 · 에스크로 · 백업 · 파기(작업 목록 S3)

## 목표
작업 목록 S3 를 factory 계약의 keys.h 이름으로 구현한다(명세: main 커밋 46f7450 의 PRD R1.5 · R2.6 · R17.2,
작업 목록 S3). 계약 원문은 `.git/harness/factory/f-20261024-041346-92f1/run.json` 의 plan(“keys.h: IKwkProvider…”)에 있다.

쓰기 허용 경로: `libs/nvrstore/include/nvrstore/keys.h` · `libs/nvrstore/src/keys*.cpp` · `libs/nvrstore/src/kwk_*.cpp` ·
`libs/nvrstore/tests/keys_test.cpp`.

## 구조(어디에 무엇이 있나)
- `include/nvrstore/keys.h` — IKwkProvider · KwkScope · make*KwkProvider · KeyStore · KeyRing · NodeKey · KekRotation · KeyBackup · recFilePath.
- `src/keys.cpp` — keys.db(스키마 · PRAGMA) · KeyStore(open · restore · wrap · node_keys · rotateKek · rotateKwk · exportEscrow · backup · pruneBackups) · KeyRing(LRU 슬랩 · shred).
- `src/keys_legacy.cpp` — c38 이 지울 [[deprecated]] 어댑터: `KeyStore::openOrCreate(kek_bin, passphrase)` · 옛 `KeyRing(RecIndex&, KeyStore&)` · 3인자 getOrCreate · 2인자 shred, 그리고 패스프레이즈 KWK 공급자(`detail::makePassphraseKwkProvider`).
- `src/kwk_dpapi.cpp`(WIN32) · `src/kwk_systemd.cpp`(비 WIN32) · `src/kwk_test.cpp`(NVR_INSECURE_DEV) — 빌드 포함은 c01 의 `nvr_glob_sources` 예외가 처리.
- `tests/keys_test.cpp` — S3 완료 기준 시험. 강제 종료 시험은 같은 실행 파일을 자식으로 띄운다(`KeysChild.DISABLED_*`, test_support 의 Process 패턴).

## 진행
- [x] 명세 · 계약 · 기존 호출부 조사
- [x] keys.h — 공개 API(아래 "API 요약")
- [x] keys.cpp — keys.db · KeyStore · KeyRing · 옛 openOrCreate(+ kek.bin 들여오기)
- [x] keys_legacy.cpp — 옛 KeyRing 생성자 · 3인자 getOrCreate · 2인자 shred · recindex 메타 비추기 · 패스프레이즈 공급자
- [x] kwk_dpapi.cpp · kwk_systemd.cpp · kwk_test.cpp (systemd · test 는 이 PC 구성에서 컴파일되지 않는다 — 아래 "남은 것")
- [x] keys_test.cpp — 16건(아래)
- [x] check.ps1 전체 통과 확인(종료 코드 0, ctest 366/366)

## API 요약(keys.h)
- `IKwkProvider{name, create(KwkScope, kdf&), load(KwkScope, kdf), destroy(KwkScope)}` · `makeDpapiKwkProvider()`(WIN32) ·
  `makeSystemdKwkProvider()`(비 WIN32) · `makeTestKwkProvider(pass)`(NVR_INSECURE_DEV).
- `KeyStore::open(data_dir, provider, node_uuid)` · `restore(data_dir, provider, escrow, recovery_pass, nkb)` ·
  `wrap/unwrap(aad, …)` · `nodeKey(kind, aud)` · `nodeKey(kind, aud, version)` · `addNodeKeyVersion` · `retireNodeKey` ·
  `rotateKek(progress, batch_rows=500)` · `kekRotation()` · `rotateKwk(next)` · `exportEscrow(out, pass, iter)` ·
  `backup(B, dir)` · `pruneBackups(B, now, dir)`. [[deprecated]] `openOrCreate(kek_bin, passphrase, iter)`.
- `KeyRing(KeyStore&, KeyRingOptions{capacity 256, idle 15분})` · `getOrCreate(DekScope, camera, day, suite, ref)` ·
  `byId` · `shred(DekScope, camera, day, ref, ShredReason) → key_id` · `clear()` · `expireIdle()` · `cachedCount()`.
  [[deprecated]] `KeyRing(RecIndex&, KeyStore&)` · `getOrCreate(camera, day, suite)` · `shred(camera, day)`.
- AAD: `nvr-kek/2/<node>/<kek_id>` · `nvr-dek/2/<scope>/<camera>/<day>/<ref>/<suite>` · `nvr-node-key/2/<name>/<aud>/<version>` ·
  `nvr-escrow/2/<node>/<kek_id>`. KCV = HMAC-SHA256(KEK, "nvr-kcv")[:16]. kek_id = `kek-<node 8hex>-<meta.kek_seq>`.
- 기존 `kekIdOf`(SHA-256 앞 8B)는 keys.cpp 안의 익명 함수였고 호출부가 없어 지웠다.

## 시험(libs/nvrstore/tests/keys_test.cpp)
KeysDbSchemaKekFileAndReopen · KcvMismatchRefusesStart · TestPassphraseProviderRefusedInProductionBuild(#ifndef NVR_INSECURE_DEV) ·
RotateKwkRewrapsKekFilesAndDestroysOldProvider · NodeKeysVersionsAndAud · KeyRingGetOrCreateUsesKeysDbAndSlashAad ·
ShredRemovesWrappedDekFromKeysDbAndWal · LruEvictionIdleAndClearZeroizeCache · NewDekSurvivesHardKillRightAfterGetOrCreate ·
KekRotationResumesAfterHardKillAndNeedsEscrow · EscrowAndBackupRestoreIntoEmptyDirectory · KeyBackupRetentionPrune ·
DpapiKwkRoundTripWindowsOnly(#ifdef _WIN32) · LegacyOpenOrCreateUsesKeysDbAndKekBin · LegacyKeyRingMirrorsMetadataOnlyIntoRecIndex ·
BlockFileWithKeyRingDek. 자식 프로세스 도우미 `KeysChild.DISABLED_NewDekThenKill` · `DISABLED_RotateKekKilledInSecondBatch`.

## 검증 기록
- `cmake --build build/check --config Release --target nvrstore_test` → 경고(C4996 deprecated 제외) · 오류 없음.
- `build\check\bin\Release\nvrstore_test.exe --gtest_filter=StoreTest.*Key*:…` → 키 시험 16건 + 걸린 2건 모두 통과(2.4초).
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, "100% tests passed, 0 tests failed out of 366"
  (575초). 서버 record · ingest · playback · 통합(cluster 의 kek.bin 복사 포함) · nvr-export 시험이 옛 어댑터로 그대로 통과.

## 발견
- 소유 밖 호출부가 recindex 의 keys 표를 직접 읽는다: `apps/nvr-server/src/record/storage_manager.cpp:74`(`index_.keyById` → shred),
  `apps/nvr-server/tests/record/{storage_manager,recorder}_test.cpp`(`index->keyFor/keyById`). keys.db 로만 옮기면 이 시험이 깨진다
  → 옛 KeyRing 생성자(어댑터)만 recindex keys 표에 **키 자료 없는 메타 행**(wrapped 빈 값, id = keys.db dek.id)을 비춰 둔다(DECISIONS 1).
- `apps/nvr-server/tests/integration/cluster_test.cpp:42` 가 A 의 `keys/kek.bin` 을 B 로 복사해 같은 KEK 를 쓰게 한다(카메라 비밀번호 복제).
  → 어댑터는 kek.bin 을 kek-<id>.bin 과 같은 내용으로 쓰고, keys.db 없이 kek.bin 만 있으면 그 KEK 를 들여온다.
- nvr-export 는 `--kek` 파일이 있는지 본다 → 어댑터가 kek.bin 을 계속 만든다.
- 내부 헤더(src/*.h)는 쓰기 허용 경로가 아니다 → 작업 목록의 `keys_db.cpp` 는 따로 두지 않고 keys.cpp 에 넣었다.

## 남은 것 · 다음 카드에 넘길 것
- c08: storage_manager.cpp · record 시험의 `index.keyFor/keyById` 를 KeyRing 으로 옮긴 뒤 recindex keys 표를 지운다(DECISIONS 1).
  표가 없어지면 `mirrorLegacy` 는 저절로 아무 일도 하지 않는다.
- c25: server.cpp 를 `KeyStore::open(data_dir, *makeDpapiKwkProvider(), node_uuid)` + `KeyRing(KeyStore&)` 로, audit.key ·
  media.ticket_key 를 `nodeKey(Audit)` · `nodeKey(Ticket, aud)` 로. 주기 작업에서 `KeyRing::expireIdle()` · `KeyStore::pruneBackups()`.
- c11: nvr-export 를 `KeyStore::open` 으로.
- 컴파일 확인 못 한 파일: `kwk_systemd.cpp`(Linux 만) · `kwk_test.cpp`(NVR_INSECURE_DEV 만). 둘 다 짧고 공개 헤더만 쓴다.
- PRD 변경 필요(보고): R1.5 KEK 교체 3단계는 dek · node_keys 만 다시 감싼다. 그런데 TLS 개인 키(`<data>/tls/`, R17.4)도
  KEK 로 감싸므로 4단계에서 옛 KEK 를 지우면 풀 수 없게 된다. 제안: 3단계에 "<data>/tls/ 의 감싼 키" 를 넣거나 TLS 키를
  node_keys 처럼 keys.db 에 둔다. (이 카드의 `KeyStore::unwrap` 은 교체 중에는 retiring KEK 로도 풀어 본다.)
