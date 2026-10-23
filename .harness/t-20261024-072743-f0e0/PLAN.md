# PLAN — c06 `.nvb` 포맷 v2 · 검증기 · 복구 v2(작업 목록 S1 · S2)

## 목표
작업 목록(main 46f7450 `docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md`) 카드 S1 · S2 를 PRD(같은 커밋 `docs/prds/2026-10-23-…아키텍처.md`) R2.2 · R2.3 · R2.7 · R2.8 그대로 구현한다.
기존 소비자(apps/nvr-server record · playback · 시험 synth, apps/nvr-export)는 소유 밖이라 옛 생성 경로를 `[[deprecated]]` 어댑터로 남기고, 어댑터도 v2 를 쓴다.
판정: `scripts/check.ps1` 종료 코드 0.

## 쓰기 소유
`libs/nvrstore/include/nvrstore/{block,verify,recovery}.h` · `libs/nvrstore/src/block*.cpp` · `src/block_internal.h` · `src/{verify,recovery}.cpp` · `tests/{block,recovery,verify}_test.cpp`.
`tests/test_util.h` · `libs/nvrcore/types.h`(Frame.clock_unsynced 는 이미 있음) · 소비자 코드는 소유 밖 — 고치지 않았다.

## 진행
- [x] 명세 읽기(PRD R1.3 · R2.1~R2.8, 작업 목록 S1 · S2), 기존 block/recovery 코드 · 소비자 사용처 파악
- [x] `block.h` — v2 API: `DataKey` · `KeyResolver` · `FileKind` · `FileHeaderInfo`(camera · node · ref · kind + 읽을 때 채우는 key_id · cipher_suite · key_day) · `SegmentInfo.kind` · `CloseReason` · `FileSummary` · `FileEnd` · 예외 `FileExists` · `BadHeader`(`BadVersion`) · `HeaderAuthFailed` · `KeyMissing` · `ReadStatus{… Downgrade, End, BadTail}` · flags bit4 RECOVERED · bit5 CLOCK_UNSYNCED · type 4 FILE_END · `kMaxPayload` 16 MiB · `Record.tag`
- [x] `BlockWriter::create(path, info, DataKey, policy)` — CreateFileW(CREATE_NEW)+_open_osfhandle / open(O_CREAT|O_EXCL), 있으면 FileExists. file_salt = kc_random(32), 파일 키 = `AeadContext::derived(suite, DEK, "nvr-rec-file/2", context R2.2)`, 헤더 태그(domain 2), 헤더 뒤 fdatasync + 부모 디렉터리 fsync(Linux)
- [x] 논스 = domain ‖ 0×7 ‖ seq(BE). 레코드 AAD = 헤더 32B
- [x] `close(CloseReason)` → FILE_END(JSON, 세그먼트 표) + Tail 16B + fdatasync → `FileSummary{last_seq, file_end_tag, size}`
- [x] 5초 상한: `tick(now)` + `writeFrame` 안에서 실제 시계로 같은 검사(Segment 5초 · Second 1초), `durableUs()`
- [x] `BlockReader::open(path, resolver)` — BadHeader/BadVersion → KeyMissing → 파일 키 → 헤더 태그(HeaderAuthFailed). `readRecordAt`: Downgrade(suite≠0 인데 ENCRYPTED 없음) · RECOVERED 면 domain 1 · FILE_END 뒤 End · Tail 틀림 BadTail. `readFileEnd()`
- [x] suite 0 쓰기 · 읽기는 `#ifdef NVR_INSECURE_DEV` 안(운영 빌드는 BadHeader · 쓰기 거부)
- [x] 옛 어댑터: `BlockWriter(path, info, AeadContext*, policy)` · `close()` · `BlockReader(path, AeadContext*)` · `headerMacOk()` · `recoverFile(path, AeadContext*, from, truncate)` — 모두 `[[deprecated]]`, v2 를 쓰고(`kdf=0x80`, DECISIONS 1) 옛 상태값으로 바꿔 준다(FILE_END·End→Eof, Downgrade→AuthFailed, BadTail→BadHeader)
- [x] `verify.h` / `verify.cpp` — `verifyFile(path, resolver, anchor)` R2.7 판정 표 · `VerifyReport` · `FileAnchor` · `verdictName`
- [x] `recovery.h` / `recovery.cpp` — `recoverFile(path, resolver, from)`: 헤더 태그 검증(실패면 예외, 파일 그대로) → 처음부터 인증 → 자르기 → **fsync** → (열린 세그먼트) SEG_END · FILE_END(reason recovered) domain 1 · RECOVERED + Tail → fsync. 결정적(DECISIONS 2 · 3)
- [x] 시험: block_test(S1) · recovery_test · verify_test(S2) — 아래 "확인"
- [x] 전체 검사 `scripts/check.ps1` — 결과는 아래 "확인"

## 코드 위치 · 새로 온 사람을 위한 안내
- 포맷 상수 · API: `libs/nvrstore/include/nvrstore/block.h`. 내부 공용(레코드 인코딩 · Tail · FILE_END JSON · compat KDK · 파일 도구 · `ReaderAccess`): `src/block_internal.h`, 구현 `src/block.cpp`.
- 헤더 바이트 위치는 PRD R2.2 표 그대로(`createFile` · `parseHeader` · `fileKeyContext`). 파일 키 context 순서는 `block_test.cpp` 의 `specFileKey` 가 구현과 따로 다시 만들어 대조한다.
- FILE_END 의 start/end/frames/bytes 는 `detail::fileEndJson` · `fileEndUs` 가 세그먼트 표에서 계산 — Writer 와 복구가 같은 식을 써서 복구가 결정적이다. FILE_END 레코드: codec META · track Metadata · seg_no = 다음 세그먼트 번호.
- 시험 도구(`makeKey` · `resolverOf` · `writeV2` · `readAll` · `specFileKey` …)는 `block_test.cpp` 에 정의, 다른 두 시험 파일은 선언만(DECISIONS 7).

## 확인(이 세션에서 돌린 명령과 결과)
- 구성: `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:\workspace_cpp\nvr-deps` → 0
- `cmake --build build/check --config Release --target nvrstore_test` → 0(오류 없음)
- `build/check/bin/Release/nvrstore_test.exe` → 58 tests PASSED(그중 이 카드 시험 36건: RoundTrip 2 · StoreTest 13 · Recovery 7 · Verify 10 + 옛 어댑터 2 … 필터 실행으로 확인)
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 1회차 → 종료 8, 399 중 3 실패: `Ingest.AuthFailuresBackOff…`(시험 카메라 기동 3회 실패) · `IngestRecord…/h264`(RTP 5초 끊김 뒤 재접속 → 세그먼트 길이) · `MediaTicket.IssueVerifyRoundTripAndErrors`(DECISIONS 8 — base64 패딩 비트)
- 같은 빌드로 `ctest -R "MediaTicket|Ingest.AuthFailuresBackOff|IngestRecord|Recorder|Playback|Export|nvrstore|Store|Recovery|Verify|RoundTrip"` → 106/106 통과(옛 어댑터 소비자 Recorder · Playback · Export · Ingest 포함)
- `check.ps1` 2회차 → 종료 8, 399 중 1 실패: `MediaServerTest.LiveLatencyP99IsRecorded`(p99 108.9 ms > 100 ms, 라이브 경로 — nvrstore 를 쓰지 않음). 단독 `ctest -R "LiveLatencyP99|MediaTicket" --repeat until-fail:3` → LiveLatency 3회 통과, MediaTicket 은 다시 흔들려 실패
- 결론: 이 카드가 고친 nvrstore 와 그 소비자 시험은 모두 통과. 남은 실패는 소유 밖의 부하 · 무작위 흔들림이다(DECISIONS 8).

## 남은 일 · 다른 카드에 넘기는 것
- c38: 어댑터 · `kdf 0x80` 분기 · `test_util.h` 의 옛 `writeTestFile` 삭제, 시험 도구를 `test_util.h` 로.
- S5 · S7 · E4: 소비자를 새 API 로 — 리더 먼저(DECISIONS 1 · 8). Recorder 는 `durableUs()` · `tick()` · `FileSummary`(감사 rec.file_close 앵커) · `RecoveryResult.truncated_bytes`(감사 rec.recover)를 쓴다.
- PRD 변경 필요(DECISIONS 8): R2.7/R2.8 `DataKey` 에 camera 없음.
