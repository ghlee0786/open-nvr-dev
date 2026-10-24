# PLAN — 실서버 + 더미 카메라 10대 + 실클라이언트 함께 띄우기

## 목표
이 PC 에서 실제 nvr-server(Dev 설정) + tools/onvif-sim 10대 + 실제 nvr-client 를 함께 띄워 그리드에 라이브 영상이 나오게
하고, 붙이며 드러난 불일치 · 버그를 고치고 시험을 더한다. 실행 스크립트 `.dev/run-demo.ps1` · 설명 `.dev/README-demo.md`.
판정: `scripts/check.ps1` 종료 0 + 스크린샷 확인.

## 진행
- [x] 기준 검사(변경 전): `scripts/check.ps1` → 617/617 통과, EXIT=0
- [x] `.dev/run-demo.ps1`(빌드 → sim setup/up → 서버 → 첫 실행 등록 · 녹화 · 레이아웃 → 클라이언트, `-Stop` · `-Reset` · `-NoClient`)
- [x] `.dev/screenshot.ps1`(PrintWindow 창 캡처) · `.dev/check-playback.py`(재생 경로 확인)
- [x] 실제로 돌려 확인 — 서버 10/10 녹화 수신, 탐색 10대, 조사 10대 ok, 2×2 · 4×4 스크린샷에 영상, 지연 오버레이 값, 재생 10/10
- [x] 버그 1(서버 RTSP): mediamtx 의 challenge 없는 401 → "지원하는 인증 방식이 없다" 로 영구 실패 — 고침 + 시험
- [x] 버그 2(서버 수집): 사다리 단계 stream ≥ 2 를 수집이 stream 1 로 뭉갬 → 해당 타일 영원히 "연결 중" — 고침 + 시험
- [x] 실서버 종단 시험 `RealServer.LoginLayoutAndLiveVideoFromServerProcess`(ctest, offscreen)
- [x] `.dev/README-demo.md`
- [x] 최종 `scripts/check.ps1` → 620/620 통과, EXIT=0

## 찾은 것(불일치 · 버그)
1. **RTSP 선제 인증 + mediamtx** (`apps/nvr-server/src/rtsp/rtsp_client.cpp` onDescribe):
   서버는 rtsp_cache 의 nonce 로 선제 Digest 를 보낸다. mediamtx(gortsplib)는 nonce 가 연결마다 다르고, 틀린 Authorization 에는
   **WWW-Authenticate 없는** 401 을 준 뒤 연결을 닫는다(직접 소켓으로 확인: 같은 연결 200, 새 연결 + 옛 nonce 401, 헤더 없음).
   기존 코드는 challenge 를 못 읽으면 바로 `unsupported` 실패 → 백오프 → 같은 캐시로 다시 → 영구 실패.
   CPU 가 바빠 한 번 끊긴 뒤(또는 서버 재시작 뒤) 카메라 10대 모두 `recording: 0` 이 됐다.
   가짜 RTSP 서버 시험이 놓친 이유: 가짜는 거절한 401 에도 늘 새 challenge 를 실었다 → mediamtx 그대로의 경우를 시험에 더했다.
2. **스트림 사다리 stream ≥ 2** (`apps/nvr-server/src/ingest/camera_session_manager.cpp`):
   Media 서버는 tile_px 로 사다리 단계를 골라 LiveHub (카메라, stream) 를 구독한다(sub 가 녹화 · 라이브 프로파일이 아니면
   stream = 2 + media_profiles 위치). 수집의 acquireLive/releaseLive 는 `stream = stream == 0 ? 0 : 1` 로 뭉개 stream 1 채널을
   열고 프레임을 (카메라, 1) 로 냈다 → (카메라, 3) 구독자에게 프레임이 오지 않아 cam01 · cam04 등 7대의 타일이 "연결 중" 에 머묾.
   가짜가 놓친 이유: Media 시험은 LiveHub 에 직접 프레임을 넣고 수집 시험은 stream 0 · 1 만 acquire 했다.
3. **(고치지 않음) recording_state 없음**: 클라이언트는 서버 recording_state 로만 ● REC — 서버에 카메라 목록 필드 · SSE 가 없어
   늘 "○ 녹화 안 됨"(DECISIONS 3). SSE `GET /api/v1/events/stream` 은 404 → 클라이언트는 SSE 를 멈추고 정상 동작.
4. **(원인 못 찾음) 첫 실행 클라이언트의 "탭이 없다"**: PC 가 CPU 100% 이던 때 두 번(14:18 — 3분 넘게 그대로, 14:45 — 9초 시점
   3/3) 서버 레이아웃을 못 받았다. 그 뒤 임시 디버그 출력(qWarning, 지금은 지움)으로 10번 넘게 다시 해 봤으나(새 데이터 폴더 ·
   다른 클라이언트 동시 접속 · 서버 막 기동 직후) 매번 2초 안에 받았다. 시간 초과 경로는 장애 조치 → 재로그인 → onlineChanged →
   재요청으로 회복되므로 영구 미수신을 설명하는 코드 경로를 찾지 못했다. README-demo 의 알려진 한계에 적었다.
5. 맞았던 것(확인만): 로그인 DTO · 클러스터 노드 · REST 경로 · 레이아웃 JSON(R11) · If-Match/판 · media-endpoint + 티켓 HELLO ·
   Media 프레이밍(rx/tx 확장 · catch_up) · STREAM_INFO 코덱/extradata(H.264 · H.265 둘 다 D3D11VA 디코딩).

## 코드 위치(새로 온 사람용)
- 데모: `.dev/run-demo.ps1` · `.dev/screenshot.ps1` · `.dev/check-playback.py` · `.dev/README-demo.md`(공개 저장소 제외 폴더)
- 서버 RTSP 인증: `apps/nvr-server/src/rtsp/rtsp_client.cpp` `onDescribe` · 시험 `apps/nvr-server/tests/rtsp/rtsp_client_fake_test.cpp`
  `RtspClientFake.RejectedPreemptiveWithoutChallengeStartsOver`
- 수집 채널: `apps/nvr-server/src/ingest/camera_session_manager.cpp`(Target::profile_urls · Channel::name · configureLocked ·
  acquire/releaseLive · reconcile · invalidateSdp · diagnostics) · 시험 `apps/nvr-server/tests/ingest/ingest_test.cpp`
  `Ingest.LadderStepStreamOpensItsOwnProfile` · 사다리 매핑 `apps/nvr-server/src/live/ladder.h`
- 실서버 종단 시험: `apps/nvr-client/tests/e2e/real_server_test.cpp`(+ `apps/nvr-client/CMakeLists.txt` 의 e2e 블록 —
  `apps/nvr-server/tests/integration/server_env.cpp` 의 ServerProcess 재사용)

## 검증(명령과 결과)
- 기준: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → `100% tests passed, 0 tests failed out of 617`, EXIT=0
- `nvr_rtsp_test.exe --gtest_filter=RtspClientFake*:*StaleNonce*` → 14 통과(새 시험 포함)
- `nvrsrv_ingest_test.exe --gtest_filter=Ingest.LadderStep*:Ingest.LiveChannel*` → 2 통과
- `nvrsrv_media_test.exe --gtest_filter=*Ladder*` → 2 통과
- `nvr_client_e2e_test.exe`(QT_QPA_PLATFORM=offscreen) → 1 통과(4.2초)
- 데모: `run-demo.ps1 -Reset` → 탐색 10대 · 조사 10대 ok · 등록 10 · 레이아웃 판 1 · `녹화 수신 중 10/10대`
- 스크린샷(`data/demo/`, gitignore): shot1(고치기 전 "탭이 없다") · shot2/3(고치기 전 "연결 중" 2~4칸) · shot4(2×2 네 칸 영상,
  H.264/H.265 D3D11VA, 오버레이 서버 tx−rx p50 0.5 ms · 수신→표시 p50 ≈ 22 ms) · shot5(Ctrl+Tab → 4×4, 10칸 모두 영상)
- 재생: `python .dev/check-playback.py` → `재생 확인 10/10대`(카메라마다 녹화 구간 5~7개 · 약 290초, 키프레임 포함)
- 최종: `scripts/check.ps1` → `100% tests passed, 0 tests failed out of 620`, EXIT=0(새 시험 3개 포함:
  RealServer.LoginLayoutAndLiveVideoFromServerProcess 4.7초 · Ingest.LadderStepStreamOpensItsOwnProfile · RtspClientFake.RejectedPreemptiveWithoutChallengeStartsOver)

## 남은 일 · 보고에 남길 것
- 서버 `recording_state`(카메라 목록 · SSE) — 서버 기능 추가라 이번 범위 밖(DECISIONS 3)
- 첫 실행 "탭이 없다" 간헐 현상 — 원인 미상(위 4)
- 다른 factory 가 apps/nvr-server 를 고치는 중: 이번 서버 변경은 rtsp_client.cpp 한 블록 · camera_session_manager.cpp(.h 주석
  · saveCache 인자 형) 뿐이다
