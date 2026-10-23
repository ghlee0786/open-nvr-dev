# PLAN — c10 카메라 타일(T1–T9) · 그리드 뷰 · 드래그 앤 드롭 · 스트림 사다리 정책(계약 13)

## 목표
`apps/nvr-client/src/gridview/` 에 계약 13(LiveHandle · ILiveSource · LiveStatus · TileState · GridView)을 구현하고
`apps/nvr-client/tests/gridview/` 에 오프스크린 시험을 둔다. 디자인 문서(main 판) '카메라 타일 상태' · S1-10 · S1-13 · 공통 규칙을 따른다.

## 계약 13 원문(작업 프롬프트에서 잘려 있어 계획 세션 기록에서 읽음)
`C:\Users\lsiri\.claude\projects\D--workspace-cpp-nvr--harness-worktrees-f-20261024-002920-8040-plan\*.jsonl` 의 "## 13." 절:
- `enum class TileState { T1Recording, T2Selected, T3Event, T4Reconnecting, T5AuthFailed, T6Forbidden, T7MainSwitch, T8DecoderOverload, T9DropTarget }`
- `struct LiveStatus { enum class Conn { Idle, Connecting, Live, Reconnecting, AuthFailed, Forbidden, Error } conn; int attempt; int64_t next_retry_us; QString reason; bool main_stream, switching, i_only; QString profile; QSize video_size; double fps; }`
- `LiveHandle : QObject { pipeline() · status() · setStatus() · signal statusChanged() }` · `ILiveSource { open(camera, tile_px, owner) · resize(handle, tile_px) · close(handle) }`
- `GridView(LayoutModel*, tab, ILiveSource*, parent)` · `tabId()` · 선택/최대화/병합 슬롯 · `setCameraInfo(std::function<CameraLabel(QString)>)` · `setRecording` · `flashEvent` · `setOverlayVisible`

## 진행
- [x] `src/gridview/live_source.h/.cpp` — 계약 타입. LiveHandle 은 `video::LivePipeline`(Live) 을 자식으로 만든다. `CameraLabel{name, area_path, can_view}`(결정 1).
- [x] `src/gridview/tile_widget.h/.cpp` — 순수 함수 `tileStates(LiveStatus, TileFlags) → std::set<TileState>`, TileWidget(VideoWidget + 덧그림 TileOverlay).
  - 상단: 이름 · 지역 경로(폭 < 260px 이면 이름만, 말줄임) / 오른쪽 배지 `⚑ 유형 시각` · `I-ONLY` · `⟳ 전환 중` · `MAIN · 자동` · `● REC` 또는 연결돼 있으면 `○ 녹화 안 됨`.
  - 하단: OSD 시각(최신 프레임 ts_us, Asia/Seoul) · SUB/MAIN · 해상도(status.video_size → 없으면 파이프라인 통계) · fps.
  - 가운데: 빈 칸 "카메라를 끌어다 놓으세요" · T9 "놓으면 바꾸기 · Shift 교환" · T6 "볼 권한 없음" · T4 "✕ 끊김 · 원인 · n회차 · n초 후 재시도" · T5 "✕ 인증 실패 · 재시도 멈춤" · 연결 중.
  - 테두리 2px: T3 ev(바깥) · T2 ac(이벤트가 있으면 안쪽) · T9 ac 점선. T3 는 10초(`kEventShowMs`) 뒤 사라진다.
  - T4 · T5 · Error = `setDimmed` + `setHoldLastFrame`, switching = `setHoldLastFrame`. T8 = 파이프라인 `overloadChanged` 또는 status.i_only.
  - 색: 영상 칸은 다크 토큰 고정, 빈 칸은 지금 테마 · themeChanged 에 다시 칠함(결정 7).
- [x] `src/gridview/grid_view.h/.cpp` — GridView 와 순수 함수 `needsRestep(QSize current_req, QSize new_px)`.
  - `cellRects(grid, size, 2)` 로 배치. gridChanged(같은 탭) · replaced · tabsChanged 에 sync: 같은 (r,c) 의 타일을 재사용하고 카메라가 같으면 연결 유지, 바뀌거나 빈 칸이 되면 close, 사라진 칸은 close + 타일 삭제.
  - open 은 뷰가 보이고 칸 크기가 있을 때(결정 4), tile_px = 크기 × devicePixelRatio. 크기 변경은 0.5초 단발 타이머(디바운스) 뒤 `needsRestep` 이면 resize.
  - 선택: 클릭 · Shift+클릭 직사각형(병합 칸까지 넓힘) · 방향키(병합 칸 경계 기준 이웃). Enter 최대화(한 타일을 뷰 전체로, 나머지 숨김) · Esc 복원. 슬롯 mergeSelection · unmergeSelected · clearSelected 는 LayoutModel 로.
  - DnD: 카메라 MIME → 놓은 칸 + 뒤의 빈 칸(결정 3). 타일 끌기 → `application/x-nvr-tile`(window="main"), 같은 탭의 다른 칸에 놓으면 `LayoutModel::dropTile`(Shift = 교환). 다른 탭 타일은 받지 않는다.
  - 지연 오버레이 켜고 끄기 → 모든 타일(새 타일 포함)의 VideoWidget.
- [x] `tests/gridview/grid_view_test.cpp` — 13개(아래).
- [x] DECISIONS.md

## 시험(tests/gridview/grid_view_test.cpp)
가짜 ILiveSource: open 마다 LiveHandle(owner) 을 만들어 Live 상태로 두고, feed 면 `test::makeSampleStream(H264, 320, 240, 30, 10)` 프레임을 파이프라인에 넣는다. open · resize · close 를 기록한다.
- NeedsRestep.DebouncedSizeHysteresis — 처음/같음/정확히 20%/초과/감소/너비만/빈 크기
- TileStates.MapsStatusAndFlags — 각 Conn · 플래그 → 집합
- OpensOncePerCameraCellAndShowsFrames — 2×2(카메라 3) → open 3번(카메라마다 1, 400×300), 실제 디코딩 화면 · "SUB · 320×240", 디바운스 뒤에도 resize · close 없음
- ClearCloseAndReplaceReopens — 비우기 → close, 다른 카메라 → close + open, 같은 칸 타일 재사용, 뷰 삭제 → 남은 연결 close
- MergeAndUnmergeChangeTileCount — Shift 범위 → 병합 → 타일 1개(연결 유지) → 해제 → 4개
- ResizeIsDebouncedWithHysteresis — 10% 증가 무시, 잇단 변경은 0.5초 뒤 마지막 크기로 한 번, 감소는 다시 알림
- StatusAndFlagsShowTileStates — REC/○ 녹화 안 됨 · ⚑ · I-ONLY(overloadChanged) · MAIN · T4 글 · T5 · T6(닫고 다시 안 엶)
- CameraMimeDropFillsCells — T9 표시 · 바꾸기 · 여러 개(돌아서 빈 칸)
- TileMimeMovesOrSwapsInSameTab — 이동 · Shift 교환 · 다른 탭 거절
- ArrowKeysMoveSelectionAcrossMergedCells — 방향키 · 병합 칸 · Shift+클릭 범위
- EnterMaximizesAndEscRestores — 최대화 기하 · 숨김 · 큰 칸 resize · 복원 resize
- OverlayToggleReachesAllTiles
- RepaintsOnThemeChange — 빈 칸 픽셀이 pn(다크 → 라이트)으로, paint 이벤트 발생, 간격은 bg

## 확인한 명령 · 결과
- 구성: `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:/workspace_cpp/nvr-deps`
- `cmake --build build/check --config Release --parallel --target nvr_client_gridview_test` → 오류 0 · `warning C` 0
- `build/check/bin/Release/nvr_client_gridview_test.exe`(PATH 에 nvr-deps/ffmpeg/bin · Qt/6.x/msvc2022_64/bin, QT_QPA_PLATFORM=offscreen) → 13/13 통과, `--gtest_repeat=5` → 5회 모두 13/13
- 전체 검사 `scripts/check.ps1` → (아래 '전체 검사' 참고)

## 전체 검사
- 1회차 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 빌드 단계 종료 코드 1.
  원인은 `nvr_client_actions_test` 의 vcpkg `z-applocal` 후처리가 `bin/Release/swresample-6.dll` 을 여는 중
  "permission denied"(병렬 빌드에서 여러 시험 대상이 같은 DLL 을 동시에 복사) — 이 카드 코드가 아니다. 같은 때 다른 작업이 vcpkg 잠금을 쥐고 있었다.
- 2회차 같은 명령 → 빌드 성공, ctest 434개 중 432 통과 · 2 실패(종료 코드 8):
  `LiveHub.UnsubscribeFromInsideConsumer`(live_hub_test.cpp:211) · `MediaServerTest.LiveLatencyP99IsRecorded`(media_server_test.cpp:692, 222/300).
  둘 다 서버 시험이고 이 카드는 건드리지 않았다. `ctest -R "<두 시험>" --repeat until-fail:3` 단독 → 3회 모두 통과
  → 병렬 부하(다른 작업이 같은 PC 를 쓰는 중)에서의 시간 흔들림으로 본다.
- gridview 시험 13개는 전체 검사 안에서도 모두 통과(#120–#132).

## 남은 일 · 이어받는 사람에게
- 조립(c11)이 할 일: ILiveSource 구현(Media 연결 · OPEN_LIVE{stream:"auto", tile_px} · STREAM_INFO → LiveStatus.profile/video_size/main_stream · 재연결 상태), setCameraInfo(이름 · 지역 경로 · perm::LIVE), SSE recording_state → setRecording, event → flashEvent, ActionRegistry 동작 → 슬롯(병합 · 해제 · 비우기 · 오버레이).
- 범위 밖(이 카드 아님): T0 단계 표시 · T3s · T10–T13, 10초 되돌리기 토스트, 끌기 미리보기 그림, 분리 창 사이 타일 이동(window 필드는 늘 "main").
