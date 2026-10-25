# PLAN — c3 타일 상태 T0–T13(+T3s) · Tile 캔버스 모양 (t-20261025-175420-a933)

## 목표
설계 문서 '카메라 타일 상태 T0–T13'(docs/designs/2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md 438행~) 과
docs/designs/wireframes/Tile.dc.html 대로 `apps/nvr-client/src/gridview/tile_widget.*` · `grid_view.*` 를 넓힌다.
T0 · T3s · T10–T13 추가, 겹칠 때 우선순위, 배지 · 테두리 · 가운데 안내 · 상단/하단 띠를 캔버스와 맞춘다.
동적 속성 'tileState'(대표) · 'tileStates'(QStringList)를 늘 갱신. 기존 공개 API 는 더하기만. 시간 기반 상태는 주입 시계로 시험.
시험은 tests/gridview(고정 sleep 없이 조건 대기), E2E 는 e2e/scenarios/s1-tile-*.json.

## 배경 — 앞선 시도
- 1eb43ea(t-20261024-232435-ec68) → 되돌림 5614337, dcc2903(t-20261025-011939-ea5d) → 되돌림 967216c. 사유는 부하성 흔들림.
- 이번에는 dcc2903 의 gridview 코드 · 시험 · 시나리오를 되살린 뒤(`git show dcc2903:<경로> > <경로>`),
  실제 시간에 기대던 곳을 모두 주입 시계(TileClock)로 바꾸고 시험을 다시 썼다. 결정은 DECISIONS.md(앞선 결정 1–7 은 dcc2903 기록).

## 관련 코드
- `src/gridview/live_source.h/.cpp` — `TileState`(T0…T13 · T3s), `tileStateId`, `RecordingState`.
- `src/gridview/tile_widget.h/.cpp` — `TileClock`(주입 시계), 상태 판정 `tileStates`(순수 함수) · 대표 상태 `primaryTileState` ·
  깜박임 `eventBorderVisible`, 무수신 판정 `stalled()`(kStallMs 5초), `TileOverlay::paintEvent`(상단 띠 · 하단 칩 · 가운데 띠 · 테두리),
  글(`badges` · `osdText` · `streamText` · `messageText`), `refresh()` 가 속성 tileState · tileStates 를 갱신.
- `src/gridview/grid_view.h/.cpp` — 타일 objectName `S1-10-<행>-<열>`, 빈 탭 카드 `S1-13`(+[분할 편집] 신호 gridEditRequested · [탭 닫기]),
  `setClock` · `setRecordingState` · `flashEvent(critical)` · `clearEvent` · `setFailover` · `setTileLocked`.
- 부르는 쪽(이 카드가 못 고침): `src/app/app_controller.cpp`(setRecording · flashEvent), `src/screens/live/live_screen.cpp`(setFailover 를 있으면 부름),
  `src/screens/live/live_page.cpp`(gridEditRequested(QString) 를 있으면 이음).

## 진행
- [x] 앞선 시도 코드 되살림 · 현재 main 과 맞물림 확인(외부 호출부 grep)
- [x] TileClock 주입(TileWidget::setClock · GridView::setClock), monoUs/wallUs 직접 호출 제거
- [x] tileStates 속성을 QStringList 로(계약)
- [x] 무수신 5초 = T4(설계 T4 정의) — 실서버에서 카메라가 멈추면 T4 가 나오게
- [x] 시험: 가짜 시계로 T0 경과 ms · 10초 경계 → T4, 깜박임 0.5초 · 10초 뒤 유지, T3s 는 시간 지나도 유지, 녹화 공백 12→15초,
      무수신 → T4 → 화면 재개 → T1, 우선순위 모든 쌍, 상태별 offscreen 렌더(갤러리 15칸 속성 + 테두리 픽셀)
- [x] E2E: s1-tile-maximize-main 의 tileStates 를 배열로, 고정 pause 를 조건 대기로, s1-tile-disconnect(더미 카메라 멈춤 · 재개) 추가
- [ ] 빌드 · gridview 시험 · 전체 check.ps1 (아래 '검증')

## 검증
(아래에 명령과 결과를 적는다)

## 남은 일 · 이어받는 사람에게
- scripts/e2e.ps1 에 `sim` 단계가 있어야 s1-tile-disconnect 가 돈다(DECISIONS 3).
- 조립(app_controller.cpp)에 이을 것(앞선 결정 5): recording_state gap → setRecordingState(Gap), 알람 심각도 → flashEvent(critical),
  확인 → clearEvent, 조작 잠금(S1-18, c1) → setTileLocked. 서버 전환은 live_screen 이 이미 setFailover 를 부른다.
- 헤디드 E2E 는 실제 창 · 마우스가 필요해 이 작업에서 돌리지 않았다.
