# PLAN — c3 타일 상태 T0–T13(+T3s) · Tile 캔버스 모양 (t-20261025-195339-a38d, 세 번째 시도)

## 목표
설계 문서 '카메라 타일 상태 T0–T13'(docs/designs/2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md) 과
docs/designs/wireframes/Tile.dc.html 대로 `apps/nvr-client/src/gridview/tile_widget.*` · `grid_view.*` 를 넓힌다.
T0 · T3s · T10–T13 추가, 겹칠 때 우선순위, 배지 · 테두리 · 가운데 안내 · 상단/하단 띠를 캔버스와 맞춘다.
동적 속성 'tileState'(대표) · 'tileStates'(QStringList)를 늘 갱신. 기존 공개 API 는 더하기만. 시간 기반 상태는 주입 시계로 시험.

## 배경 — 앞선 시도
- 직전 시도 t-20261025-175420-a933(브랜치 끝 69c0615, 합친 커밋 ad32f39)는 통합 브랜치에서 check.ps1 실패 2건으로
  되돌려졌다(7cb94ca). 그 시도의 PLAN · DECISIONS 는 `git show ad32f39:.harness/t-20261025-175420-a933/PLAN.md` 로 본다.
  그보다 앞선 결정(1–7)은 `git show dcc2903:.harness/t-20261025-011939-ea5d/DECISIONS.md`.
- 이번 시도: 69c0615 의 gridview 코드 · 시험 · 시나리오를 `git show 69c0615:<경로> > <경로>` 로 되살리고,
  실패 2건의 원인을 찾아 고친다.

## 관련 코드
- `src/gridview/live_source.h/.cpp` — `TileState`(T0…T13 · T3s), `tileStateId`, `RecordingState`.
- `src/gridview/tile_widget.h/.cpp` — `TileClock`(주입 시계), 상태 판정 `tileStates`(순수 함수) · 대표 상태 `primaryTileState` ·
  깜박임 `eventBorderVisible`, 무수신 판정 `stalled()`(kStallMs 5초), `TileOverlay::paintEvent`, `refresh()` 가 속성 tileState · tileStates 갱신.
- `src/gridview/grid_view.h/.cpp` — 타일 objectName `S1-10-<행>-<열>`, 빈 탭 카드 `S1-13`, `setClock` · `setRecordingState` ·
  `flashEvent(critical)` · `clearEvent` · `setFailover` · `setTileLocked`.
- 시험: `tests/gridview/grid_view_test.cpp`. E2E: `e2e/scenarios/s1-tile-*.json`.

## 진행
- [x] 69c0615 의 파일 되살림(gridview 6개 파일 · 시험 · s1-tile-*.json 4개)
- [x] 전체 check.ps1 로 실패 찾기 — 이 브랜치(main + c6)에서는 `GridViewTest.EventBlinksThenStaysUntilCleared` 1건(매번 실패)
- [x] 원인: 시험이 가짜 시계를 60초 · 1시간 미는 동안 시험 영상이 끝나 있어 무수신 5초 = T4 가 대표 상태를 가렸다(구현은 설계대로).
      시험에 `refeed(TileWidget*)`(새 화면을 넣고 T4 가 풀릴 때까지 조건 대기)를 더해 두 곳에서 부른다. DECISIONS 1.
- [x] 부하 반복 시험 · 전체 check.ps1 재확인

## 검증
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`(되살린 직후) → exit 8, 1004 중 1 실패(EventBlinksThenStaysUntilCleared)
- `powershell -File .harness/t-20261025-195339-a38d/rt.ps1 -Build`(gridview 26개 시험, -j16, until-fail:6) → 100% 통과
- 위 도우미로 gridview -j26 · 10회 + 동시에 Playback|Live|App|Video 시험 137개 -j16 · 2회 → 둘 다 100% 통과
- 고친 뒤 `scripts/check.ps1` → `100% tests passed, 0 tests failed out of 1004`, exit=0

## 남은 일 · 이어받는 사람에게
- 통합 브랜치의 두 번째 실패는 이름이 잘려 이 작업에서 재현하지 못했다(DECISIONS 2). 다시 나오면 그 출력으로 이어 고친다.
- scripts/e2e.ps1 에 `sim` 단계가 있어야 `s1-tile-disconnect.json` 이 돈다(앞선 결정 3, 이 카드가 못 고치는 경로).
- 조립(app_controller.cpp)에 이을 것: recording_state gap → setRecordingState(Gap), 알람 심각도 → flashEvent(critical),
  확인 → clearEvent, 조작 잠금(S1-18, c1) → setTileLocked.
- 헤디드 E2E(s1-tile-*)는 실제 창 · 서버가 필요해 이 작업에서 돌리지 않았다.
- `.harness/t-20261025-195339-a38d/rt.ps1` 는 gridview 시험 반복 실행 도우미다($TEMP 쓰기가 막혀 여기 두었다).
