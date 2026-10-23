# PLAN — t-20261024-033136-14bc: 부하에 약한 시험 고치기

## 목표
다른 작업의 빌드와 겹치면 `scripts/check.ps1` 의 ctest 에서 깨지는 시험을, 판정 조건은 그대로 두고 "고정 sleep 뒤 단언" ·
"짧은 기동 대기" 를 "조건이 맞을 때까지 짧은 간격으로 확인 + 넉넉한 상한" 으로 바꾼다. 제품 코드 · CMake · check.ps1 ·
ctest 재시도 · 프로세스 우선순위는 건드리지 않는다. 바꿀 수 있는 경로는 `**/tests/**` · `tests/**` 뿐이다.

## 관련 코드 위치
- 시험 지원: `apps/nvr-server/tests/support/test_support.{h,cpp}` — `nvr::test::waitUntil`(이번에 추가), `TestCamera`, `rtspDescribe`
- LiveHub: `apps/nvr-server/tests/live/live_hub_test.cpp` (제품: `src/live/live_hub.cpp`, 1초 넘게 밀리면 다음 IDR 까지 건너뜀)
- 재생: `apps/nvr-server/tests/playback/playback_test.cpp` (제품: `src/playback/playback_session.cpp`, 역재생은 GOP 를 한 번에 통째로 보냄)
- Media: `apps/nvr-server/tests/media/media_server_test.cpp` (제품: `src/media/media_server.cpp`, 송신 큐 300 ms 넘게 밀리면 버림)
- RTSP: `apps/nvr-server/tests/rtsp/rtsp_client_test.cpp`
- 이중화: `apps/nvr-server/tests/cluster/cluster_test.cpp`, 통합: `apps/nvr-server/tests/integration/server_env.{h,cpp}`

## 진행
- [x] 시험 지원에 `nvr::test::waitUntil(pred, timeout = 30s)` (10 ms 간격) 추가
- [x] TestCamera: 준비 대기 서버 · 게시자 단계마다 60초, 생성자는 실패하면 새 포트로 처음부터(모두 3번), `startPublishers()` 는 같은 포트로 3번
- [x] `rtspDescribe` 기본 timeout 2초 → 10초(한 번 묻고 바로 단언하는 시험용. 되풀이해 묻는 곳은 1초를 따로 줌)
- [x] LiveHub.UnsubscribeFromInsideConsumer: 콜백 1회 + release 1회가 될 때까지 대기 → 200 ms "더 오지 않음" 창 → 원래 단언
- [x] LiveHub.CachedFramesAreMarkedCatchUpWithArrivalTime: 13개 올 때까지 대기 → 200 ms 창 → 원래 단언
- [x] LiveHub.SlowConsumerSkipsToNextIdrWithoutAffectingOthers: 200 ms sleep → "40 다음" · "50 다음" 프레임이 올 때까지 대기. `waitCount` 기본 상한 5초 → 30초
- [x] MediaServerTest.LiveLatencyP99IsRecorded: 표본 300개가 모일 때까지(최대 60초) 계속 넣음. p99 < 100 ms 기준은 그대로
- [x] PlaybackTest.TwoCamerasShareOneClock: 1.5초 sleep → 두 카메라 모두 20장 넘게 올 때까지 대기
- [x] PlaybackTest 같은 형태: StreamInfoThenFramesPacedAtOneX(2초 → 61장), EightXSendsOnlyKeyframes…(2초 → 16장), ReverseOneX…(2.5초 → 40장 넘게 + GOP END 3개), ReverseEightX…(1.5초 → 6장), GapCarries…(5초 상한 → 기본), StepForwardAndBackward…(step(-1) 은 pos 가 올 때까지), FullSendQueuePausesWithoutLoss(500 ms → blocked_at+10 장 넘게), `Collector::waitFor` 기본 상한 10초 → 30초
- [x] RtspClientUdp.StreamsOverUdp: 자체 mediamtx 기동 10초/게시 20초 → 단계마다 60초, 실패하면 새 포트로 서버 + 게시자 처음부터(모두 3번)
- [x] ClusterTest.DoesNotPromoteWithoutWitness: 3초 창은 두고, fail_count ≥ 3 이 될 때까지(최대 30초) 대기한 뒤 원래 단언
- [x] 통합 `ServerProcess::start`: REST 대기 20초 → 60초
- [x] 전체 `scripts/check.ps1` 통과 확인
- [x] 부하(CPU 부하 프로세스) 아래 고친 시험 `ctest -R` 5회 반복

## 고치지 않은 것(같은 형태를 찾아본 결과와 이유)
- `record/recorder_test.cpp:43` 500 ms sleep(둘째 세그먼트가 열린 뒤 설정 변경): 세그먼트가 "열렸다" 를 시험에서 볼 방법이 없다(제품 코드 변경 필요). 한 스레드 안의 연속 동작이라 위험은 낮다.
- `playback_test.cpp` StepForwardAndBackwardWhilePaused 의 pause 직후 100 ms: pause 때 나가는 프레임 수를 미리 알 수 없어 조건으로 바꿀 수 없다. 같은 flushDue 호출 안에서 연달아 나가므로 위험은 낮다.
- 부정 검사 창(그 시간 동안 일이 "일어나지 않아야" 하는 것)은 부하에서 거짓 실패를 내지 않으므로 그대로: ingest 1500 ms · 500 ms · 1 s, `FullSendQueuePausesWithoutLoss` 의 100 ms · 700 ms, integration Failover 12초 루프, RtspClientClose 500 ms, Process.DestructorKills 300 ms.
- 시간 측정 자체가 판정인 단언(기준값 그대로): PlaybackTest 1x 속도 ±20% · wall > 1.5 s, 두 카메라 동기 < 100 ms, 공백 뒤 < 1 s, 8x "1초 15장 이하", Media p99 < 100 ms, RtspClientLatency p99 ≤ 5 ms, RtspClientCodec fps 30±2(RTP 시각 기준이라 부하 영향 적음).
- 이미 조건 대기인 곳(상한 10~45초)은 그대로: ingest · onvif probe · integration e2e/cluster · Media `Client::next`(5초) 등.

## 검증(명령과 결과)
- 기준(고치기 전 코드, 다른 worktree 빌드와 겹친 상태): `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`
  → 종료 코드 8, `99% tests passed, 2 tests failed out of 315`
  - `Codecs/EndToEnd.RecordsLiveAndPlaysBackThroughServerProcess/h264`: `"mediamtx 를 띄우지 못했다: "`(로그가 비어 있음 — mediamtx 가 10초 안에 아무것도 못 씀, 3번 모두)
  - `MediaServerTest.LiveLatencyP99IsRecorded`: `lat.size()` 178 ≠ 300
- 고친 뒤: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 315`, MSVC 경고 0, ctest 253.6초
- 부하 반복: `$TEMP/loadrun.ps1`(PATH 를 check.ps1 과 같이 맞추고, `python burn.py` CPU 부하 프로세스 4개를 띄운 채
  `ctest --test-dir build/check -C Release --output-on-failure --timeout 300 -R "LiveHub|PlaybackTest|MediaServerTest|RtspClient|TestCamera|ClusterTest.DoesNotPromote|EndToEnd|Ingest"` 5번)
  → 5번 모두 `100% tests passed, 0 tests failed out of 62`(회당 약 3분, 03:56~04:12). 실행 중 전체 CPU 사용률 76~84%
  (Get-Counter). 끝난 뒤 burn.py · mediamtx · ffmpeg 프로세스 0개.
- 한계: 부하는 CPU 부하 프로세스 4개(+ 다른 worktree 작업)로 걸었다. cmake 병렬 빌드로 건 부하로는 따로 반복하지 않았다
  (기준 검사 자체가 다른 worktree 빌드와 겹친 상태였고, 그때 위 2건이 재현됐다).
