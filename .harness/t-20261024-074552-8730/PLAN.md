# PLAN — c11 조립(src/app): 실행 가능한 클라이언트 기반 (factory f-20261024-002920-8040)

## 목표
이 브랜치(c1–c10 이 모두 들어간 통합 브랜치)에서 `apps/nvr-client/src/app/` 에 모든 영역을 잇는 조립을 만든다. 화면 세부(S0–S23)는 만들지 않는다.
쓰기 범위: `apps/nvr-client/src/app/**` · `apps/nvr-client/tests/app/**` · `apps/nvr-client/src/sysmon/**` · `apps/nvr-client/tests/sysmon/**`.
확인: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 종료 코드 0.

계약 원문: `D:/workspace_cpp/nvr/.git/harness/factory/f-20261024-002920-8040/run.json` 의 `plan.contracts`
(`node -e 'console.log(require("./run.json").plan.contracts)'`). 계약 14(조립)는 한 줄 — "src/app 의 AppController 가 모든 영역을 잇는다".
각 영역의 판단은 `.harness/<카드 작업 id>/DECISIONS.md`(이 브랜치에 있음).

## 진행
- [x] 추가 1: `sysmon/local_resource_sampler.cpp` 표본 스레드 `QThread::LowPriority` → 보통 우선순위. `tests/sysmon/sysmon_test.cpp` 의 우회 `startNormalPriority` 를 걷어내고 `sampler.start(…)` 로.
- [x] `src/app/app_live_source.{h,cpp}` — `AppLiveSource : ILiveSource`
- [x] `src/app/app_controller.{h,cpp}` — `AppController`
- [x] `src/app/login_dialog.{h,cpp}` — 임시 로그인 대화 상자(2차에서 S0 로 바뀜)
- [x] `src/app/main.cpp` — 명령줄 · NVR_PASSWORD · 대화 상자 · `--overlay`
- [x] `tests/app/app_test.cpp` — 종단 시험 2개
- [x] 빌드 · 시험 · check.ps1 (아래 "검증")

## 구조(새로 온 사람용)
- `AppController`(src/app/app_controller.h 머리 주석에 전체 연결도)
  - 세션 `net::SessionManager` → `net::RestLayoutRemote` → `layout::LayoutSync(model, remote, appDataDir()/layout-cache.json)` — 동기화는 첫 `loggedIn` 때 `start()`.
  - `layout::LayoutModel::replaced`(캐시 · 서버 판 · 409 병합) → `ActionRegistry::applyUserOverrides(layout.shortcuts)` + `WindowManager::restore(layout.windows)`(지금 창과 다를 때만) + 탭 바 · 그리드.
  - `ActionRegistry::keysChanged` → `LayoutModel::setShortcuts(userOverrides())`(layout → 레지스트리 반영 중에는 되쓰지 않음 `applying_keys_`).
  - 동작: `registerDefaults` 전부를 메인 창에 `addAction`. `workspace.*` · `app.fullscreen` · `theme.toggle` · `grid.layout.NxN` · `tab.*` · `tile.*` · `grid.merge/unmerge` · `window.detach.next/prev` · `live.latency_overlay`(체크형). `app.palette` 는 `CommandPalette` 가 스스로 잇는다. 작업 공간 → `setActiveScopes(scopesFor(w))`(라이브 = Grid+Live, 재생 = Playback).
  - 메인 창: 라이브 = `QTabBar`(objectName `liveTabs`) + 활성 탭 `GridView`(분리 창에 있으면 안내 글). 다른 작업 공간은 MainWindow 의 '준비 중'.
  - AppBar: 제목 "NVR — <사용자>", 이 PC = `LocalResourceSampler`(1초), 서버 = `health_interval_ms`(기본 2초)마다 `GET /api/v1/system/health` → `fromHealthJson`. 범위 전환은 AppBar 가 스스로(서버로 바꾸면 바로 한 번 폴링). mainMenu = 작업 공간 · 팔레트 · 전체 화면 · 테마 · 오버레이 · 분리 · 종료.
  - 상태 표시줄: `statusConnection`(연결됨/다시 연결 중…/…) · `statusNode`("노드 B") · `statusPending`("저장 대기", LayoutSync dirty 일 때) · failedOver 알림은 `showNotice(notice, 10초)`.
  - SSE: `recording_state` → setRecording, `event` → flashEvent(DECISIONS 1).
  - 카메라: `loggedIn` · `sessionRestored` 때 `GET /api/v1/cameras` → 타일 이름 · 팔레트 카메라.
- `AppLiveSource`(src/app/app_live_source.h 머리 주석)
  - 라이브마다 `fetchMediaEndpoint(live)` → `MediaConnection`(미디어 스레드 하나 "nvr-media" 로 moveToThread) → `openLive(camera, "auto", tile_px)`.
  - STREAM_INFO · FRAME 은 미디어 스레드에서 직접(Sink 잠금 + stream_id 검사) `setStreamInfo` · `pushFrame`. 상태 신호는 GUI 스레드(gen 으로 늦은 신호 버림).
  - resize: 같은 연결에서 `close(old)` + `openLive(new px)`, 다음 STREAM_INFO 에서 `pipeline->reset()` → VideoWidget 이 새 첫 화면까지 이전 화면 유지(switching=true, `firstFrame` 에 false).
  - 실패: unauthorized → AuthFailed · forbidden/403 → Forbidden(재시도 멈춤) · 그 밖 Error + 백오프 1→2→5초 · Media 끊김 → `reportConnectionLost` 뒤 `sessionRestored`/`loggedIn` 에 모두 다시 엶.
- 시험 `tests/app/app_test.cpp`(대상 `nvr_client_app_test`): FakeHttpServer A · B(로그인 · cameras · media-endpoint · me/layout(공유 store) · system/health · SSE) + FakeMediaServer A · B(cam1 = H.264, cam2 = H.265 sample_video).
  - `AppTest.EndToEndLiveLayoutAndFailover` — 로그인 → 2×2 레이아웃 → OPEN_LIVE tile_px · 티켓 HELLO → 표시 · 오버레이 → SSE → Ctrl+4 → 0.5초 뒤 PUT(If-Match 1) → resize(CLOSE + 작은 tile_px) → A 닫음 → B 재로그인 · "노드 B(Active) 로 전환됨" · 라이브 복원 · 대화 상자 없음 → 409 병합 재저장 → 단축키 덮어쓰기 저장.
  - `AppTest.LiveSourceFailureStates` — AuthFailed(재시도 없음) · Forbidden · Error 백오프 · close 없이 지워도 정리.

## 결정
`DECISIONS.md` 참고(SSE 형식 · 분리 탭 안내 · 순환 범위 · 재연결 범위 · 티켓 · 공개 API 무변경).

## 검증
- 첫 빌드에서 `app_controller.h` 의 `QPointer<GridView>` 가 불완전 타입이라 `nvr-client`(main.cpp) 컴파일 오류 → 헤더에서 `gridview/grid_view.h` 를 include 해 고침.
- `cmake --build build/check --config Release --parallel` → 성공, `warning C` 0건.
- `build/check/bin/Release/nvr_client_app_test.exe` → 2개 통과(9.2 s · 4.0 s). Qt 경고 출력 없음.
- 부하(보통 우선순위 `powershell -Command while($true){}` 8개, 4코어 8논리) 아래:
  `nvr_client_app_test.exe` 3번 → 3번 모두 2/2 통과(52.7 s · 34.1 s · 36.5 s),
  `nvr_client_sysmon_test.exe`(우선순위 우회를 걷어낸 뒤) → 10/10 통과(6.0 s). 부하 프로세스는 끝낸 뒤 지웠다.
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 476`
  (앞 작업 474 + 이 작업 2, 비활성 `ProcessHelper.Sleep` · `SpawnAndSleep` 2개 별도), 빌드 로그 `warning C` 0건.
- 실행 파일 `nvr-client.exe` 를 손으로 띄워 보지는 않았다(대화 상자 · 실제 서버가 필요). 조립 경로는 AppController 를 그대로 쓰는 종단 시험이 덮는다.

## 남은 일
- 실제 nvr-server 와의 종단 시험은 2차(목표에서 제외).
