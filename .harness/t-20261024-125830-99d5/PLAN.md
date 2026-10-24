# 시험 안정화 2차 — PLAN

## 목표
서버 보안 factory 브랜치에서 통합 검사를 흔든 시험을 고친다(판정 조건은 약하게 하지 않는다).
1. Recorder.StartRecoversTruncatedOpenFile 등 "현재 시각 기준 과거 구간 → 날짜 · 파일 개수 단언" 시험이 UTC 자정 근처에서 깨지는 것.
2. MediaServerTest.LiveLatencyP99IsRecorded 의 기능 판정과 p99 < 100 ms 성능 기준을 나눈다(perf 라벨 · RUN_SERIAL, check 는 -LE perf, nightly 에 perf 단독 단계).
3. 서버 시험 전체에서 같은 형태의 성능 판정을 찾아 같은 방식으로 나눈다.
4. TicketHelloRejectsForged… 는 시험만 확인해 보고(ticket.cpp 는 고치지 않는다).

쓰기 범위: apps/nvr-server/tests/** · scripts/check.ps1 · scripts/check.sh · .github/workflows/nightly.yml.

## 진행
- [x] 1. `rectest::pastStartUs(back_us, span_us)` 헬퍼(record_env.h) — 구간이 자정을 넘으면 자정 1분 전에 끝나게 앞당김.
  - 고친 시험: Recorder.SegmentsCloseAtIdrAfterTargetAndNewValueAppliesToNextSegment(13초) · Recorder.ChannelDownClosesFileAndModeOffStopsRecording(22초) · Recorder.StartRecoversTruncatedOpenFile(11초) · StorageManager.VolumeUsageDeletesOldestUnlockedFiles(123초).
  - 의도적으로 자정을 넘는 시험: 기존 Recorder.FileClosesAtUtcDayAndHourBoundariesAndUsesCipherSuite(1시간 상한 + 자정, 파일 3개, 재생은 보지 않음) 외에
    **Recorder.RecordingAcrossMidnightSplitsFilesAndPlaysContinuously** 를 더함 — 20261020 23:59:50 ~ 20261021 00:00:10, 파일 2개(자정 IDR 에서 나뉨, DEK 다름) · span 1개 · PlaybackSession 1x 로 자정 2초 전부터 자정 1초 뒤까지 프레임이 하나도 빠지지 않고 GAP 없음.
  - 다른 후보 확인: integration/e2e_test 는 실제 카메라 실시간 녹화라 시각을 고를 수 없고 파일 개수를 단언하지 않음(spans==1 은 자정에도 이어진 span 이라 유지). playback/media 시험은 이미 고정 날짜(20261020) 사용.
- [x] 2. Media 분리
  - fixture(Client · FakeControl · liveFrame · errorFor · MediaServerTest)를 `tests/media/media_env.h`(namespace mediatest)로 옮김. 표본 수집은 fixture 의 `collectLiveTimes(n)`.
  - 기능: MediaServerTest.LiveLatencyP99IsRecorded — 표본 300개, rx ≥ 시험 시작 monotonic, rx ≤ tx ≤ 시험 끝 monotonic, rx · tx 가 프레임 순서대로 줄지 않음, catch_up 아님, 서버 통계 count ≥ 300 · 0 ≤ p50 ≤ p99 ≤ max.
  - 성능: MediaServerPerf.LiveLatencyP99Under100ms(media_perf_test.cpp, 실행 파일 nvrsrv_media_perf_test, LABELS perf · RUN_SERIAL TRUE · TIMEOUT 300). 기준 100 ms 그대로.
- [x] 3. 다른 성능 판정 조사(아래 "조사 목록") — RtspClientLatency.RxToCallbackP99Under5ms 를 RtspClientPerf.RxToCallbackP99Under5ms 로 perf 실행 파일 nvr_rtsp_perf_test 로 옮김.
- [x] 스크립트: check.ps1 `-Perf exclude|include|only`(기본 exclude = `-LE perf`, 환경 변수 NVR_CHECK_PERF), UTF-8 BOM 넣음. check.sh 셋째 인자 · NVR_CHECK_PERF 같은 뜻. nightly.yml 에 perf(Windows/Linux) 단계(`-Perf only` / `only`) — check 뒤, `!cancelled()`.
  - check.sh · nightly.yml 은 이 브랜치에 없어서 main 의 내용 + 이번 변경으로 새로 만듦(DECISIONS 6).
- [x] 4. Ticket 확인(아래).
- [x] 검증(아래 "검증" 에 결과)

## 조사 목록(목표 3) — 서버 시험의 시간 · 속도 단언
| 시험 | 단언 | 판단 |
|---|---|---|
| MediaServerTest.LiveLatencyP99IsRecorded | p99 < 100 ms | **성능 → 분리**(MediaServerPerf.LiveLatencyP99Under100ms) |
| RtspClientLatency.RxToCallbackP99Under5ms/H264·H265 | p99 ≤ 5 ms | **성능 → perf 로 이동**(RtspClientPerf.…). 기능 판정은 RtspClientCodec.StagesFirstKeyframeTimestampsAndFps 가 이미 봄 |
| PlaybackTest.StreamInfoThenFramesPacedAtOneX | 1x 속도 ±20 % | 기능(배속이 맞는지) — 유지 |
| PlaybackTest.EightXSendsOnlyKeyframesAtMostFifteenPerSecond | 초당 15장 이하 | 기능(제품 규칙의 상한, 부하가 오면 더 적어질 뿐) — 유지 |
| PlaybackTest.TwoCamerasShareOneClock | 같은 시각 프레임의 송신 차 < 100 ms | 기능(시계 공유) — 유지 |
| PlaybackTest 공백 시험 | 공백 뒤 첫 프레임 < 1초 | 기능(공백 20초를 기다리지 않음) — 유지 |
| OnvifDiscovery.MulticastDiscoverEndsWithinTimeout | 1.4 s ≤ t < 5 s | 기능(타임아웃 준수) — 유지 |
| Ingest fast_start 재시도 | 다음 시도 < 2초 | 기능(백오프 없음) — 유지 |
| RtpClockDrift / RtpClock.* | ±50 ms | 모의 시계 계산(실시간 무관) — 유지 |
| ClockMonitor offset ±150 ms | | 가짜 SNTP 값 확인 — 유지 |
| RtspClientCodec fps ≈ 30 ± 2 | | 타임스탬프 간격(실시간 무관) — 유지 |

## Ticket(목표 4)
- `MediaServerTest.TicketHelloRejectsForgedExpiredAndOtherCamera` 의 첫 거절은 `tamperLastChar` — 서명(HMAC 32바이트 → base64url 43글자)의 마지막 글자를 'A'↔'B'(그 밖은 'A')로 바꾼다.
  마지막 글자는 데이터 4비트 + 버려지는 2비트라, 원래 글자가 'A' 일 때(1/16) 'B' 로 바꾸면 버려지는 비트만 바뀌어 같은 바이트로 풀린다 → 이 브랜치의 ticket.cpp 는 통과시켜 시험이 실패한다.
- main 의 82ee15c(ticket.cpp `unb64url` 가 다시 인코딩해 비교, 비정규형 거절)와 합쳐지면 이 경우 malformed → `unauthorized` 로 거절되어 통과한다. 같은 함수를 쓰는 `MediaTicket.IssueVerifyRoundTripAndErrors`(err 가 bad_signature 또는 malformed) 도 같다.
- 이 브랜치에서는 ticket.cpp · 시험 모두 고치지 않았다.

## 코드 위치
- apps/nvr-server/tests/record/{record_env.h, recorder_test.cpp, storage_manager_test.cpp, CMakeLists.txt}
- apps/nvr-server/tests/media/{media_env.h, media_server_test.cpp, media_perf_test.cpp, CMakeLists.txt}
- apps/nvr-server/tests/rtsp/{rtsp_client_test.cpp, rtsp_perf_test.cpp, CMakeLists.txt}
- scripts/check.ps1 · scripts/check.sh · .github/workflows/nightly.yml

## 검증
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 0, `100% tests passed, 0 tests failed out of 437`(perf 3건 제외).
  새 시험 Recorder.RecordingAcrossMidnightSplitsFilesAndPlaysContinuously(3.4 s) · MediaServerTest.LiveLatencyP99IsRecorded(4.8 s) 통과.
  (첫 실행은 CMake 수정 전에 시작한 구성이라 record 시험 링크 실패 — 구성을 다시 한 둘째 실행이 위 결과.)
- `scripts/check.ps1 -Perf only` → 종료 0, perf 3건만 실행·통과: MediaServerPerf.LiveLatencyP99Under100ms(p99 261 us),
  Codecs/RtspClientPerf.RxToCallbackP99Under5ms/h264(p99 22 us) · /h265(p99 46 us).
- 부하: powershell 계산 루프 4개를 띄우고 `ctest -C Release -R "Recorder|MediaServer|Ticket|LiveHub|Playback" -j 4` 3회 × 2벌(스크립트는 $TEMP/stress.ps1, 시험 49건).
  - 1벌: 1회차 MediaTicket.IssueVerifyRoundTripAndErrors 실패(220행 `verifyTicket(tamperLastChar(s))` 가 통과), 2 · 3회차 49/49 통과.
  - 2벌: 1 · 2회차 49/49, 3회차 다시 MediaTicket.IssueVerifyRoundTripAndErrors 같은 실패.
  - 그 밖의 48건(Recorder · MediaServer · MediaServerTest.TicketHello… · LiveHub · Playback)은 6회 모두 통과.
  - MediaTicket 실패는 부하와 무관한 "Ticket(목표 4)" 의 비정규 base64url 경우(마지막 글자 'A'→'B', 실행마다 1/16)다. 목표대로 이 브랜치에서 ticket.cpp 를 고치지 않았고, main 의 82ee15c 와 합쳐지면 사라진다.
- `bash -n scripts/check.sh` 통과, nightly.yml 은 PyYAML 로 읽힘. Linux 쪽(check.sh · nightly)은 이 PC 에서 실행해 보지 못했다.
