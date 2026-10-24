# PLAN — c4 S1-08 카메라 트리

## 목표
Main.dc.html 왼쪽 카메라 트리 · 설계 문서 S1-08 대로 왼쪽 도크(`addLeftDock("cameraTree")`, 위젯 objectName `S1-08`):
모드 지역/그룹/전체 · 검색(이름 · IP · 모델) · 상태 필터(전체 · 끊김 n · 녹화 안 됨 n · 이벤트 n) · 카메라 행(상태 점 + 이름 + 태그),
데이터 `GET /api/v1/cameras · /regions · /groups`(없으면 그 모드만 ServerPending) + SessionManager SSE,
끌기 = layout/mime.h 카메라 MIME(폴더 = 여러 카메라 → GridView 가 빈 칸부터), 더블클릭 = `live.focusCamera`,
오른쪽 클릭 = `playback.open` · `download.open` · `camera.diagnose`.

## 진행
- [x] 기반 읽기: screens/screen_host.h · screen_context.h · ui/kit(ScreenState · featureProbe · SectionHeader) · net(RestClient · SessionManager::sseEvent) · layout/mime.h · gridview 드롭 · e2e 드라이버(objectName 으로만 찾음)
- [x] `src/screens/camera_tree/tree_model.{h,cpp}` — 순수 함수: JSON → 모델, 상태 판정(statusOf), 검색 · 필터, 개수, 행 만들기(buildRows)
- [x] `src/screens/camera_tree/camera_tree.{h,cpp}` — 위젯(머리 · 모드 세그먼트 · 검색 · 칩 · ScreenState 안 행 목록), 행 위젯 TreeRow(직접 그림), 끌기 · 메뉴 · 키보드
- [x] `src/screens/camera_tree/install.cpp` — 도크 등록, SSE · sessionRestored · loggedIn 연결, `tree.search`(Ctrl+Shift+F) → 검색 칸 포커스
- [x] `tests/camera_tree/camera_tree_test.cpp` — 12개
- [x] `e2e/scenarios/s1-tree-search.json` · `s1-tree-drag.json`
- [x] 저장소 검사(scripts/check.ps1) 결과 — 아래 "검증"
- [x] 헤디드 E2E · 비교 이미지 — 아래 "검증"

## 남은 일(이 카드 밖)
- 서버: `GET /api/v1/cameras` 에 `camera_state` · `recording_state`(지금은 SSE 전까지 점이 회색 "모름").
- `live.focusCamera` 의도 등록(라이브 카드). 등록 전 더블클릭은 "준비 중".
- 타일 objectName(DECISIONS 6) — 생기면 s1-tree-drag 에 드롭 결과 단언을 더한다.

## 코드 위치 · 구조
- `tree_model.h`: `Mode{Region,Group,All}` · `Status{Unknown,Ok,NotRecording,Offline}` · `Filter` · `Camera/Region/Group/LiveState/Row/Counts` · `buildRows(BuildInput)`.
  지역 모드: 지역 sort→이름, 지역 안에서 그 지역 카메라 먼저 · 하위 지역 뒤, 모르는 지역 = "지역 없음"(key `r:`). 필터 중에는 빈 폴더를 숨김. 폴더 태그 = 아래 보이는 카메라 수.
  카메라 태그 우선순위: 끊김 > ⚑ > 녹화 안 됨 > PTZ(capabilities.ptz 가 있으면).
- `camera_tree.cpp`: 상태 틀은 카메라 목록 판정 → (모드별) 지역 · 그룹 판정 → 행/빈 상태. 행은 objectName `S1-08-row-<i>`, 속성 kind(folder|camera) · key · label · tag · status(ok|not_recording|offline|unknown) · expanded · selected.
  다른 요소 objectName: `S1-08-count`(연결/전체) · `S1-08-mode-{region,group,all}` · `S1-08-search` · `S1-08-filter-{all,offline,not_recording,event}` · `S1-08-body`(ScreenState) · `S1-08-list` · `S1-08-menu-{playback,download,diagnose}`.
  끌기 · 메뉴가 중첩 루프를 도는 동안에는 rebuild 를 미룬다(hold_), 행은 deleteLater 로 지운다(행 자신의 클릭 처리 안에서 rebuild 가 불리므로).
- 색은 ThemeManager 토큰(ok ev rec tx tx3 tx4 rect evt sel rs pn bg ln ln2 acb act ac)만, 크기는 metrics.h, 아이콘은 기존 res/icons(magnifying-glass · x-circle-fill · circle · flag-fill). 펼침 삼각형은 QPainterPath 로 그림(res/icons 는 쓰기 범위 밖).

## 결정 · 발견
- DECISIONS.md 1–7 참고.
- 발견: 서버 `GET /cameras` 에 아직 `camera_state` · `recording_state` 가 없다(서버 필요). `live.focusCamera` 의도를 등록한 카드가 아직 없다 — 등록 전까지 더블클릭은 상태 표시줄에 "준비 중".
- 발견: 타일에 objectName 이 없어 E2E 에서 드롭 결과를 단언할 수 없다(DECISIONS 6).

## 검증
- `cmake --build build/check --config Release --target nvr_client_camera_tree_test` → `nvr_client_camera_tree_test.exe`(QT_QPA_PLATFORM=offscreen): 12/12 통과.
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 0, `100% tests passed, 0 tests failed out of 678`.
  (첫 시도는 e2e 빌드와 동시에 돌려 컴파일러 힙 부족 C1060 으로 실패 — 코드 문제 아님, 혼자 다시 돌려 통과)
- `cmake --preset e2e` · `cmake --build --preset e2e` 후
  `scripts/e2e.ps1 -NoBuild -Scenario "apps/nvr-client/e2e/scenarios/s1-tree-*.json"`:
  s1-tree-drag 22/22 통과. s1-tree-search 는 같은 실행에서 드라이버 연결 끊김(앞 클라이언트 종료와 겹침)으로 0단계 실패,
  곧바로 다시 돌릴 때는 mediamtx RTSP 18554 가 아직 비지 않아 데모가 못 뜸 → 포트가 빈 뒤 단독 실행으로 31/31 통과.
- 비교 이미지: `data/e2e/compare/s1-tree-drag-S1.png` · `s1-tree-search-S1.png`(직접 열어 봄). 캔버스와 차이:
  1) 상태 점이 모두 회색(서버가 목록에 상태를 안 싣고, 데모에서 SSE 상태 이벤트가 오지 않음) — 캔버스는 녹색/주황/빨강.
  2) 머리 개수 "0/10"(캔버스 46/48) — 같은 이유.
  3) 도크 제목 줄 "카메라" 가 머리 "카메라" 위에 한 번 더 보인다(QDockWidget 제목 — 기반 MainWindow 동작).
  4) 데모에 지역이 없어 지역 모드는 "지역 없음" 폴더 하나 · 더미 카메라가 모두 PTZ 로 보고해 태그가 모두 PTZ.
  5) 칩 글자에 캔버스의 ✕ ○ ⚑ 대신 같은 뜻의 Phosphor 아이콘(x-circle-fill · circle · flag-fill) — 디자인 시스템 지침.
  6) 머리 왼쪽 여백 0 → 12px 로 고침(고친 뒤 check 는 다시 돌렸고 e2e 화면은 다시 찍지 않음).
