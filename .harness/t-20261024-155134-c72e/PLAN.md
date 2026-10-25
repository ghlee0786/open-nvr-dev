# E4 — nvr-export CLI 키 접근 · 검증기 · 보고 (factory f-20261024-135341-e663 카드 c04) — 재시도(t-20261024-155134-c72e)

## 목표
작업 목록(docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md) E4 · PRD R2.7:
- `--passphrase` · `--kek` · `NVR_KEK_PASSPHRASE` 삭제. 키는 `KeyStore::open(data_dir, KWK 공급자)` 로만. NVR_INSECURE_DEV 빌드만 `--test-passphrase-stdin`.
- 파일은 `verifyFile` 로 판정 + `BlockReader::open` 으로 읽기. 보고 JSON `files[].verdict` · `issues` · 최상위 `integrity`. 종료 코드는 R2.7 표.
- 순서 (파일 시작 시각, file_id, seq) · DISCONTINUITY 에서 pts 기준 다시 · B 프레임 거부 · 앵커 `--audit-db` · `nvr-export verify <in.nvb>…`.

## 진행
- [x] `apps/nvr-export/src/main.cpp` 다시 씀(단일 소스 — apps/nvr-export/CMakeLists.txt 는 이 카드 소유 밖이라 main.cpp 하나만 빌드된다)
- [x] `apps/nvr-export/tests/export_test.cpp` 새 API(KeyStore::open · KeyRing(KeyStore&) · BlockWriter::create)로 다시 씀 + E4 시험
- [x] Windows 빌드 · 시험 통과(아래)
- [x] scripts/check.ps1 전체(결과는 아래 "검증")
- [ ] Linux GCC 13 빌드 — 이 PC 에 GCC · WSL 이 없어 돌려 보지 못했다. 플랫폼 분기는 `#ifdef _WIN32`(DPAPI ↔ systemd-creds)뿐이고 Linux 시험은 CREDENTIALS_DIRECTORY 로 systemd-creds 공급자를 흉내 낸다.

## 코드 위치 · 구조(main.cpp)
- `parseArgs`: `verify` 하위 명령 · `--data-dir`(필수) · `--audit-db` · `--from/--to` · `-o` · `--report`. 비밀번호 옵션 없음. `--test-passphrase-stdin` 은 `#ifdef NVR_INSECURE_DEV` 안이고 사용법에 싣지 않는다.
- `Keys`: `<data>/keys/keys.db` 를 읽기 전용으로 열어 `meta.node_id` · 활성 KEK `kwk_provider` 를 읽고 → `makeProvider`(dpapi-machine / systemd-creds / 개발 빌드 test-passphrase) → `KeyStore::open` → `KeyRing(KeyStore&)`. `resolve` 가 `KeyResolver` 다(없으면 nullptr → key_missing). dek 행 camera 와 헤더 camera 를 `verifyOne` 이 대조한다(검증기는 suite · day 만 본다).
- `AuditRows`: 감사 DB `audit` 표의 `rec.file_close`(앵커) · `rec.recover` 행.
- `orderInputs` → `verifyOne`(verifyFile) → `reportIntegrity`(files[] · integrity · 경고) → `readFrames`(BlockReader::open, 인증 실패 · Downgrade 건너뜀, 헤더가 틀린 파일은 열지 않음) → `hasBFrames`(FFmpeg 파서 POC 재정렬) → `writeMp4`(DISCONTINUITY 에서 시각 기준 다시).
- 종료 코드: `exitCodeOf` — ok · ok_open · recovered 0, incomplete · tampered 3, key_missing 1. 실패(인자 · 키 · 입출력 · 프레임 없음 · B 프레임) 1.

## 시험(apps/nvr-export/tests/export_test.cpp)
시험 노드는 이 플랫폼의 운영 KWK 공급자로 keys.db 를 만든다(Windows DPAPI 머신 범위, Linux 는 CREDENTIALS_DIRECTORY 의 nvr-kwk).
RemuxesWithoutReencoding(h264 · h265) · TamperedRecord(3) · PlaintextDowngrade(3) · DeletedMiddleRecord(3) · RecoveredFile(0 + 경고) · ShreddedDek(key_missing 1) · VerifyUsesAuditAnchor(verify 하위 명령: ok 0 · FILE_END 절단 incomplete 3 · 앵커 있으면 tampered 3) · RangeStartsAtFirstKeyframe · FilesInStartOrderAndDiscontinuityRebasesTime · RejectsBFrames(kvazaar B-GOP 또는 libx264 -bf 2, 없으면 건너뜀) · UsageHasNoPasswordOptions.

## 검증
- `cmake --build build/check --config Release --target nvr_export_test` → 경고 · 오류 없음
- `build/check/bin/Release/nvr_export_test.exe`(PATH 에 nvr-deps/ffmpeg/bin) → 12/12 통과(RejectsBFrames 는 libkvazaar 로 실제 실행)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, "100% tests passed, 0 tests failed out of 652"(Disabled 4건은 원래 꺼져 있던 것)

## 발견
- H.265 인코더는 재정렬 없는 그림도 B 슬라이스로 낸다 → 슬라이스 종류가 아니라 POC 재정렬로 B 프레임을 본다(DECISIONS 3).
- kvazaar 기본 B-GOP 는 8 이라 period 는 8 의 배수여야 한다(시험은 32).
- 검증기(verifyFile)는 dek 행과 헤더의 camera 를 대조하지 않는다(DataKey 에 camera 가 없다) — CLI 가 KeyRing 의 camera_id 로 대조한다.

## 남은 일 · 다른 카드에 넘길 것
- E3: `--mux-stdio`(이 카드 범위 밖). 보고 JSON 의 `integrity` · `files[].verdict` 를 쓴다.
- S5: rec.file_close detail 을 `{file_id, camera, key_id, last_seq, file_end_tag(16진 32자)}` 로 쓰면 `--audit-db` 가 그대로 읽는다(DECISIONS 2).

## 재시도 기록(t-20261024-155134-c72e)
- 앞선 시도(t-20261024-145538-d917, 병합 4f35612)는 통합 검사에서 2건 실패로 되돌려졌다(6760c32). 실패한 시험은 Ingest.AuthFailuresBackOffWithEventThenFixedPasswordReconnects · onvif_sim_tests — nvr-export 와 무관(DECISIONS 6).
- 이번에는 `git diff 59d5cab 4f35612 -- apps/nvr-export | git apply` 로 같은 구현을 다시 적용하고 check.ps1 을 돌렸다(결과는 아래).

### 재시도 검증(이번 세션)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 8, "99% tests passed, 1 tests failed out of 652". 실패는 `onvif_sim_tests` 하나(406초, 고정 포트 28554 의 RTSP 시뮬레이터가 60초 안에 준비되지 않음 · ffprobe 시간 초과). ExportTest 12건(ExportTest.* 10 + ExportCodecTest h264 · h265)은 모두 통과.
- `ctest --test-dir build/check -C Release -R "^onvif_sim_tests$" --timeout 600` 단독 재실행 → 통과(60.85초). 고정 포트를 쓰는 시뮬레이터 시험이라 같은 PC 에서 다른 작업 트리의 같은 시험과 겹치면 흔들리는 것으로 본다 — nvr-export 와 무관하고 이 카드 쓰기 범위 밖(tools/onvif-sim 쪽)이다.

## 다른 영역에 넘길 것(이 카드 범위 밖)
- `onvif_sim_tests` 가 고정 포트(28554 등)를 써서 병렬 작업 트리 사이에서 흔들린다. 통합 검사에서 카드를 되돌리게 만드는 원인이므로 시험 안정화 작업에서 포트를 시험마다 잡도록 바꾸는 것이 좋다.
- `Ingest.AuthFailuresBackOffWithEventThenFixedPasswordReconnects` 도 앞선 통합 검사에서 211초 끝에 실패했다(이번 실행에서는 통과).
