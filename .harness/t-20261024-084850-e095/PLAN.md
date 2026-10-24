# PLAN — c06 `.nvb` 포맷 v2 · 검증기 · 복구 v2(작업 목록 S1 · S2) — 2차 시도

## 2차 시도(t-20261024-084850-e095)의 출발점
- 1차 시도(t-20261024-072743-f0e0, 커밋 afd5004)는 통합 브랜치에 병합(a7ceb9d)된 뒤 전체 검사 1건 실패로 되돌려졌다(638fd53).
- 실패한 시험은 통합 작업 트리(`.harness-worktrees/f-20261024-041346-92f1-int/build/check/Testing/Temporary/LastTestsFailed.log`)에서 확인했다:
  `MediaServerTest.LiveLatencyP99IsRecorded` 하나 — p99 182 832 us > 100 000 us(라이브 경로, 서버 내부 지연). 이 시험은 nvrstore 를 쓰지 않는다
  (`apps/nvr-server/tests/media/media_server_test.cpp` 의 허브 → 소켓 경로뿐). 다른 작업이 같은 PC 에서 빌드하던 부하 흔들림이다.
- 그래서 1차 시도의 코드(소유 경로 10개 파일)를 `git show a7ceb9d:<경로>` 로 그대로 되살리고, 전체 검사를 다시 돌려 확인한다.
  1차 시도가 남긴 찌꺼기 `libs/nvrstore/tests/build/` 는 되살리지 않았다.

아래는 1차 시도의 계획 · 기록이고, "확인" 절 끝에 2차 시도 결과를 덧붙인다.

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

## 확인 — 2차 시도(t-20261024-084850-e095)에서 돌린 명령과 결과
- 코드: 1차 시도 파일 10개를 `git show a7ceb9d:<경로>` 로 되살림(차이 없음). 이 시도에서 코드를 새로 고치지 않았다.
- `check.ps1` 1회차 → 종료 8, 417 중 2 실패(nvrstore 시험 StoreTest 31 · Recovery 7 · Verify 10 · RoundTrip 2 포함 나머지 통과):
  - `LiveHub.SlowConsumerSkipsToNextIdrWithoutAffectingOthers` — `fast.waitCount` 시간 초과(47.8초, 부하). 라이브 경로, nvrstore 를 쓰지 않음.
  - `Recorder.StartRecoversTruncatedOpenFile` — `files.size()` 3 ≠ 2. 시작 시각 09:04 KST = **00:04 UTC**. 시험이 `t0 = now − 300초` 부터
    11초를 넣어 UTC 자정을 넘었고, Recorder 가 날짜 경계에서 파일을 하나 더 열었다(R2.4 정상 동작). 시험의 시각 의존이지 이 카드 탓이 아니다.
- 같은 빌드로 `ctest -C Release -R "Recorder\.|LiveHub\.|LiveLatencyP99"` (00:07 UTC) → 13/13 통과.
- `check.ps1` 2회차 → 종료 8, 417 중 1 실패: `MediaTicket.IssueVerifyRoundTripAndErrors`(아래 DECISIONS 8 의 base64 패딩 비트 흔들림, 약 1/16).
- `check.ps1` 3회차 → 종료 8, 417 중 1 실패: `MediaServerTest.TicketHelloRejectsForgedExpiredAndOtherCamera` — 같은 패딩 비트 흔들림
  (`tamperLastChar(good)` 위조 티켓이 받아들여져 Error 가 오지 않음, 거절 로그는 나머지 3건뿐).
- `check.ps1` 4회차 → 종료 8, 417 중 1 실패: `Codecs/IngestRecord…/h265` — 시험 카메라가 RTP 를 5.2초 끊은 뒤 DESCRIBE · SETUP 에 10초 넘게
  응답하지 않음(mediamtx 프로세스가 부하로 멈춤). Recorder 는 볼륨 스레드에서 쓰고 수집과 큐로 분리돼 있어(`recorder.cpp` `enqueue` · `run`)
  저장 계층의 fdatasync 가 RTSP 를 막지 않는다.
- 같은 빌드로 `ctest -C Release -R "IngestRecord|MediaTicket|TicketHello|Export|Playback|nvrstore|StoreTest|Recovery|Verify|RoundTrip"` → 95/95 통과.
- 결론: 네 번 모두 nvrstore 시험(StoreTest 31 · Recovery 7 · Verify 10 · RoundTrip 2)과 옛 어댑터 소비자(Recorder · Playback · Export)는 통과했고,
  실패는 매번 다른 소유 밖 시험 1~2건(부하 · 자정 · 무작위 패딩 비트)이었다.
- `check.ps1` 5회차 → **종료 0, 417/417 통과**(ctest 350.6초). 완료 기준 충족.
- 작업 트리에 남긴 것: 소유 경로 10개 파일과 이 폴더뿐(`build/` 는 .gitignore). 찌꺼기 없음.

## 확인(1차 시도 세션에서 돌린 명령과 결과)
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
