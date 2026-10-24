# 결정 기록

## 1. 날짜 경계를 피하는 시각을 고정 시각으로 하나, 현재 시각 기준으로 계산하나
- options: (a) 과거의 고정 날짜(예: 20261020 12:00) (b) 지금 − N초를 쓰되 구간이 UTC 자정을 넘으면 자정 1분 전에 끝나도록 앞당기는 헬퍼
- chosen: (b) `rectest::pastStartUs(back_us, span_us)` (apps/nvr-server/tests/record/record_env.h)
- why: StorageManager.VolumeUsageDeletesOldestUnlockedFiles 는 `enforce(nowUs())` 를 같이 부르므로 고정 과거 날짜를 쓰면 보존 기간 판단이 끼어든다. 같은 헬퍼로 네 시험을 같은 방식으로 고친다. 앞당기는 양은 최대 span+60초라 시험의 뜻이 바뀌지 않는다.
- effect: 헬퍼 하나만 바꾸면 된다. 고정 시각이 낫다면 헬퍼가 고정값을 돌려주게 바꾸면 된다(StorageManager 시험만 따로 확인).

## 2. 자정을 넘는 녹화 시험을 어디에, 무엇으로 두나
- options: (a) 기존 FileClosesAtUtcDayAndHourBoundariesAndUsesCipherSuite 로 충분하다고 보고 더하지 않음 (b) Recorder 로 자정을 넘겨 녹화하고 PlaybackSession 으로 재생까지 보는 시험을 record 시험에 더함 (c) playback 시험에 더함(synth 는 파일 하나만 써서 Recorder 가 필요)
- chosen: (b) `Recorder.RecordingAcrossMidnightSplitsFilesAndPlaysContinuously` — nvrsrv_record_test 에 nvrsrv_playback 링크를 더했다
- why: 기존 시험은 1시간 상한까지 섞여 파일 3개이고 재생(이어짐)을 보지 않는다. 목표가 "파일 2개 · 이어진 재생" 을 요구한다.
- effect: record 시험 실행 파일이 재생 모듈에도 링크된다. 옮기려면 시험 하나와 CMake 한 줄을 옮기면 된다.

## 3. perf 시험을 어떻게 ctest 라벨로 나누나
- options: (a) 같은 실행 파일에서 gtest_discover_tests 를 TEST_FILTER 로 두 번 (b) perf 시험만 담은 실행 파일을 따로 만들고 그 실행 파일에 LABELS perf · RUN_SERIAL
- chosen: (b) `nvrsrv_media_perf_test`(media_perf_test.cpp) · `nvr_rtsp_perf_test`(rtsp_perf_test.cpp). Media fixture(Client · MediaServerTest 등)는 `tests/media/media_env.h` 로 옮겨 두 파일이 함께 쓴다.
- why: `nvr_server_test` 가 이미 필터 없이 discover 하므로 (a) 는 perf 시험이 기본 실행 파일에도 남는다. `apps/nvr-server/CMakeLists.txt` 는 쓰기 범위 밖이라 helper 에 속성 인자를 더할 수 없어, 두 CMakeLists 에서 helper 와 같은 4줄 구성을 직접 한다.
- effect: 바깥에서 고칠 것(선택): `nvr_server_test` 에 `PROPERTIES …`(또는 LABELS) 인자를 더하면 두 곳의 직접 구성을 `nvr_server_test(... PROPERTIES LABELS perf RUN_SERIAL TRUE)` 로 줄일 수 있다.

## 4. RtspClientLatency.RxToCallbackP99Under5ms 도 perf 로 옮기나
- options: (a) check 에 그대로 둠 (b) perf 실행 파일로 옮기고 이름을 RtspClientPerf.RxToCallbackP99Under5ms 로
- chosen: (b)
- why: 시험 전체가 고정 지연 상한(p99 ≤ 5 ms) 판정이라 목표 3 의 대상이다. 함께 있던 기능 판정(첫 프레임이 파라미터셋을 담은 키프레임 · rx_us 가 채워짐)은 RtspClientCodec.StagesFirstKeyframeTimestampsAndFps 가 이미 본다.
- effect: 기본 check 에서 이 시험이 빠지고 야간 perf 단계에서 돈다. 되돌리려면 rtsp_perf_test.cpp 의 시험을 rtsp_client_test.cpp 로 옮기면 된다.

## 5. check 스크립트의 perf 포함 방법
- options: (a) 스위치 하나(포함/제외) (b) exclude · include · only 세 값(인자 + 환경 변수 NVR_CHECK_PERF)
- chosen: (b) — check.ps1 `-Perf exclude|include|only`, check.sh 셋째 인자, 둘 다 `NVR_CHECK_PERF`
- why: 야간 검사가 "perf 라벨만 단독으로" 돌려야 하는데, Windows 의 DLL 경로(Qt · FFmpeg) 준비가 check 스크립트 안에만 있다. only 값으로 같은 준비를 다시 쓰고 ctest 만 `-L perf` 로 돈다.
- effect: 기본은 exclude 라 기존 사용법은 그대로이고 perf 만 빠진다.

## 6. 이 브랜치에 없는 scripts/check.sh · .github/workflows/nightly.yml
- options: (a) main 의 내용을 가져와 고친 파일을 새로 만든다 (b) 만들지 않고 main 쪽 변경을 적어 둔다
- chosen: (a) — main 의 현재 내용 + 이번 변경
- why: 목표가 두 파일을 고치라고 하고 쓰기 범위에도 들어 있다. 내용이 main 과 같고 이번 변경만 더해졌으므로 main 에 합칠 때 add/add 충돌이 나도 이번 변경 쪽을 고르면 된다.
- effect: main 에 합칠 때 두 파일은 이 브랜치 쪽을 택한다. scripts/check.ps1 은 원래 이 브랜치와 main 이 다르다(출시 게이트 · BOM) — BOM 은 main 과 같게 넣었다.
