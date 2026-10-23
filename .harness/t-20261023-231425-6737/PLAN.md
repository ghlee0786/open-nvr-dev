# PLAN — c7 수집(녹화·라이브 채널 분리·재연결·diagnostics) + Recorder(IDR 정렬 세그먼트·암호화·인덱스·span)

## 목표
`apps/nvr-server/src/ingest`(nvrsrv_ingest)와 `src/record`(nvrsrv_record)를 계약 7 과 PRD R3.1 · R3.3 · R3.4(1 · 5) · R2 · R6 대로 만든다. 기준은 `scripts/check.ps1` 통과.
계약 원문은 PRD 에 없고 factory 실행 정보(`<main>/.git/harness/factory/f-20261023-213639-5880/run.json` 의 `plan.contracts`)에 있다 — "[7. 수집·녹화]" 절.

## 진행
- [x] 기준선: 변경 전 `scripts/check.ps1` → 종료 코드 0, 201/201
- [x] `src/ingest`: `CameraSessionManager`(camera_session_manager.h/.cpp), `registerRoutes`(routes.h/.cpp), CMakeLists
- [x] `src/record`: `Recorder`(recorder.h/.cpp), `StorageManager`(storage_manager.h/.cpp), `paths.h`(UTF-8 경로 도우미), CMakeLists
- [x] `tests/record`(nvrsrv_record_test, 합성 H.264 프레임): 세그먼트 경계 · 새 segment_seconds · 시간/날짜 파일 경계 · LEA suite · 끊김/모드 off · 잘린 open 파일 복구 · DEK 없는 파일 damaged · 보존 정리 · 사용률 정리 · crypto-shredding
- [x] `tests/ingest`(nvrsrv_ingest_test, 시험 카메라): H.264/H.265 약 12초 녹화 · 라이브 채널 참조 계수와 linger · 게시자 재시작 뒤 재연결(OPTIONS skipped) · 인증 실패 3회 → auth_failed + 대기 → 비밀번호 고친 뒤 reconcile · diagnostics REST
- [x] DECISIONS.md(10개)
- [x] 최종 `scripts/check.ps1` (아래 "검증")

## 코드 지도(새로 온 사람용)
- `src/ingest/camera_session_manager.cpp`
  - `Channel` 하나가 (카메라, stream) 하나. stream 0 = "record"(main, record_profile), 1 = "live"(sub, live_profile — 없으면 녹화 URL).
  - 채널을 열어 둘지는 `wantedLocked`: started · configured · enabled · URL 있음 · (녹화 원함 ‖ refs>0 ‖ linger 중).
  - 시도마다 새 `RtspClient`(io_context 스레드 2개). 콜백은 `gen`(시도 번호) 으로 늦게 온 것을 버린다. 프레임은 잠금 없이 `on_shared_frame` → sink 로 바로(복사 0회).
  - `RtspClient::stop` 은 도는 콜백을 기다리므로 `mu_` 를 쥔 채 부르지 않는다 — `closeLocked` 가 떼어 내고 `finishClosing` 이 잠금 밖에서 멈춘 뒤 `onChannelDown` 을 알린다.
  - 실패(`on_closed`) → io 로 넘겨 `onClosed`: 백오프 1·2·4·8·16·30초 ±20% × `backoff_scale`, 인증 실패 3연속이면 5분 + `camera.auth_failed`.
  - STREAMING 뒤 첫 프레임에서 `client->cache()` 를 가져와(RtspClient 는 STREAMING 을 알린 직후에 캐시를 갱신한다) 다음 시도에 쓰고 `rtsp_cache["record"|"live"]` 에 저장(io 작업으로 넘겨서).
  - 단계 로그 `nvr::log::json({cam, ch, attempt, stage, t_ms, ok, detail})`, diagnostics 의 attempts 는 채널마다 최근 50개.
- `src/record/recorder.cpp`
  - `onFrame` 등은 카메라별 큐에 넣기만 한다(64 MiB 넘으면 끊김으로 알리고 다음 IDR 까지 버림). 볼륨마다 쓰기 스레드 1개(`run`).
  - `handleFrame`: 첫 IDR 전 버림 → IDR 에서 (목표 초과 ‖ 파일 경계)면 세그먼트 닫기 → 파일 경계(256 MiB · 1시간 · UTC 날짜)면 파일 닫기 → 세그먼트 열기(이때 DB 에서 설정을 읽는다) → 쓰기.
  - 파일: `getOrCreate(camera, day, suite)` → `createFile` → `recFilePath` → 경로 UPDATE(DECISIONS 3) → BlockWriter. 세그먼트를 닫을 때 `addSegment(kind 1)` · `updateFile(open)`, 파일을 닫을 때 `updateFile(closed)`.
  - `start` → `recover`: state=open 파일을 마지막 인덱스 세그먼트 끝부터 `recoverFile` → `addSegment` → closed(인증 실패 · DEK 없음 · 예외면 damaged).
- `src/record/storage_manager.cpp`: `enforce(now)` ① retention_days ② 볼륨 사용률(가장 오래된 것부터 하나씩 지우며 다시 잼). open · locked 는 건드리지 않는다. DEK 를 쓰는 파일이 0 이 되면 `KeyRing::shred` + `"audit":"crypto.shred"` 로그.
- 시험 공용 `tests/record/record_env.h`(Env · 합성 H.264 프레임 · `verifyFile`) — `tests/ingest` 도 상대 경로로 포함한다.

## 다른 카드에 넘길 것(DECISIONS 참고)
- nvrstore(c3): `RecIndex::setFilePath` · `RecIndex::volumes()` 가 생기면 직접 SQL 두 곳을 바꾼다(DECISIONS 3).
- 앱(c10): 역할 전환 때 `Recorder::start/stop` + `setRecordingAllowed`(DECISIONS 6), cameras 변경 구독에서 `reconcile()`(DECISIONS 7), `ingest::registerRoutes(api, mgr)` 등록, `IngestOptions{secrets, live_linger_s}`.

## 검증(이 세션에서 돌린 명령과 결과)
- `cmake --build build/check --config Release --target nvrsrv_ingest nvrsrv_record nvrsrv_record_test nvrsrv_ingest_test` → 경고 0(처음 C4244 두 개는 고침)
- `build/check/bin/Release/nvrsrv_record_test.exe` → 6/6 통과(약 1.6초)
- `build/check/bin/Release/nvrsrv_ingest_test.exe`(PATH 에 nvr-deps/ffmpeg/bin) → 첫 실행 3개 실패(rtsp_cache 미저장 → 재연결의 OPTIONS 가 skipped 아님). 원인: RtspClient 가 STREAMING 단계 콜백 뒤에 cache 를 갱신. 첫 프레임에서 가져오게 고친 뒤 6/6 통과(case 당 0.1~14.6초)
- 최종 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 213`(기준선 201 + 새 시험 12), 빌드 로그의 `warning C` 0개. DISABLED 2개(ProcessHelper.*)는 c2 의 것
- `ctest --test-dir build/check -C Release -j 16 --timeout 300` → 213/213 통과, 끝난 뒤 mediamtx · ffmpeg 프로세스 0개

## 남은 일
- 이 카드 범위에서는 없다. 256 MiB 파일 경계는 코드(`kMaxFileBytes`)만 있고 시험하지 않았다(256 MiB 를 써야 해서). 1시간 · UTC 날짜 경계는 시험한다.
