# S1-08 카메라 트리 — 대조 기록

## 1. 기준
- 보드: Main.dc.html(S1 라이브 관제) 왼쪽 트리(`treeStyle` 블록) · 캔버스 1440×900 · 배율 1(클라이언트 PNG 해상도에서 읽음)
- 메모: canvas.json `n_s1` — "S1-08 카메라 트리 지역/그룹/전체(누르면 바뀜)"
- 문서: 설계 문서 S1-08 행(모드 · 검색(이름 · IP · 모델) · 상태 필터(전체 · ✕ 끊김 n · ○ 녹화 안 됨 n · ⚑ 이벤트 n) · 상태 점 + 이름 + 태그 · 폴더 끌기 = 빈 칸부터) ·
  공통 규칙(색과 의미 · 권한 · 화면 상태 · 위험 동작 · 잠금) · 디자인 시스템 2–4절(토큰 · 글자) · 표 · 트리(선택 `--sel` + 포커스 1px `--ac`)
- 클라이언트: 브랜치 `cs/s1-tree`(기준 client-batch e27a3c7) · 대조 화면 =
  `apps/nvr-client/tests/screens_camera_tree/camera_tree_fidelity_test.cpp`(offscreen, 가짜 REST listen(0), 1440×900 주 창 + `installCameraTree`).
  그림은 `NVR_GRAB_DIR=<폴더>` · `QT_QPA_FONTDIR=C:\Windows\Fonts` 를 주고 ctest `-R CameraTreeFidelity` 로 남긴다.

## 2. 요소 대조표

| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S1-08 | 트리 패널(도크 `cameraTree`) | 있음 | 왼쪽 도크 | 폭 260(최소 240) | — | 바탕 pn | — | — | 고침 | `sizeHint` 260 = 캔버스 flex-basis(전 240) |
| S1-08-head | 머리 "카메라 · n/m · ?" | 있음 | 맨 위 | 여백 10 · 12 · 아래 선 | 카메라 · 연결/전체 | tx · 개수 tx3 · 선 ln | — | 있음(오른쪽 끝) | 고침(2차) | 1차: 아래 선 · tx3 개수 · tabular 숫자. 2차: 개수가 ? 옆(오른쪽 끝)에 있던 것을 캔버스 .ph 대로 제목 바로 뒤(간격 8)로 — SectionHeader 줄의 제목 다음 자리에 끼움. 시험 `CanvasMetrics…`(간격 6~10 · 머리 왼쪽 절반). 제목 크기는 4절 |
| S1-08-modes | 지역 · 그룹 · 전체 세그먼트 | 있음 | 머리 아래 8 · 12 | 높이 31(선 1 + 안쪽 2 + 단추 25) · 균등 | 지역 그룹 전체 12.5px | 틀 bg/ln2 · 모서리 7/5 · 켜짐 acb/act 600 · 꺼짐 tx3 | — | — | 고침(2차) | 전: 높이 28 · 13px · 모서리 6/4 → 캔버스 .seg 31 · 12.5px · 7/5. 높이는 QSS(min/max-height)로 — 앱 QSS 가 polish 때 setFixedHeight 를 덮는다. 시험 높이 31 · 단추 25 |
| S1-08-search | 검색 칸 | 있음 | 8 · 12 | 폭 100% · 높이 31 | "이름 · IP 검색" | 입력 QSS(bg · ln3) | — | 툴팁(검색 범위 · Ctrl+Shift+F) | 고침(2차) | 1차: 자리 글 · 앞 돋보기 아이콘 뺌(캔버스에 없음). 2차: 높이 28 → 31(캔버스 .in 13px · 위아래 7, 초점 2px 선에서도 31). 시험 높이 31 |
| S1-08-filters | 상태 필터 칩 | 있음 | 검색 아래 · 줄 넘김 | 높이 21 · 좌우 9 · 간격 6 · 11.5px | 전체 · 끊김 n · 녹화 안 됨 n · 이벤트 n(전환 중 n = –) | 칩 ln2 · 끊김 rect · 녹화 안 됨 tx3 · 이벤트 evt · 켜짐 acb/ac/act · 꺼짐 45% | ✕(x-circle-fill) · ○(circle) · ⚑(flag-fill) SVG 12 + 글자 | 칩마다 툴팁(전환 중 = 이유) | 고침(2차) | 1차: 6칩 3줄 → 캔버스 4칩, 폭 260 에서 3 + 1 줄(flex-wrap), '전체'는 켜져도 강조 없음. 2차: 앱 QToolButton 모양이 25 높이 · 넓은 아이콘 간격이라 칩(FilterChip)을 직접 그려 높이 21 · 전체 폭 40 언저리(전 47). 서버 전환 중에는 수 = –, 상태 칩 꺼짐 + 필터 풀림(거짓 '0' · 거짓 빈 상태 없앰). 시험 `CanvasMetrics…`(높이 21 · 전체 폭 36~46) · `ServerSwitching…`(– · 꺼짐 · 툴팁) |
| S1-08-switching | 서버 전환 중 띠 | 있음(상태 때만) | 칩 아래 | 한 줄(줄바꿈) | 서버 전환 중 · 상태는 전환 뒤 다시 받습니다 | wb · wl · evt | ⟳(arrows-clockwise SVG) + 글자 | — | 고침 | 전: ⟳ 글리프 글자 → SVG 아이콘 |
| S1-08-list | 행 목록 | 있음 | 나머지 · 위 선 ln | 행 28 | — | 바탕 pn · 위 선 ln | — | — | 고침(2차) | 1차 대조표의 '같음'은 틀렸다 — 스크롤 영역 viewport · 행 묶음(S1-08-rows)이 앱 바탕 bg 였다(다크 #0B0E12 · 라이트 #EDF0F4 ↔ 캔버스 pn). viewport(`S1-08-viewport`) · 행 묶음에 pn. 시험 `CanvasMetrics…` 가 행 아래 빈 곳 픽셀 = pn(다크 · 라이트) |
| S1-08-row(폴더) | 폴더 행 | 있음 | 들여쓰기 12 + 16×깊이 · 간격 7 | 28 | 이름 12.5px · 개수 | 이름 tx 400 · 삼각형 · 개수 tx4 | ▾ ▸ 그림 삼각형 | 툴팁(대수 · 가장 급한 상태) | 고침(3차) | 전: 상태 점 · 500 굵기 → 캔버스대로 점 없음 · 400. 2차: 13px → 12.5px · 간격 6 → 7(캔버스 행 gap). 3차: 펼침 삼각형이 캔버스 작은 글리프보다 컸다(▾ 8×5 · ▸ 5×8) → 픽셀 대조로 ▾ 5×3 · ▸ 4×5, 12px 칸 왼쪽 3 |
| S1-08-row(카메라) | 카메라 행 | 있음 | 들여쓰기 12 + 16×깊이 · 간격 7 | 28 | 이름 12.5px · 태그(PTZ · 녹화 안 됨 · 끊김) | 점 ok/ev/rec · 빈 점 tx4 · 끊김 글 tx3 · 태그 tx4/rect | 점 + 태그 글자, 이벤트 = ⚑(flag-fill evt) | 툴팁(상태 · 경로) | 고침 | 전: 태그 '알람' 글자 → 캔버스 ⚑. 권한 없음 = 빗금 빈 점 + '권한 없음'. 2차: 그룹 모드의 그룹 안 순서 = 그룹 members 순서(캔버스 Group1 = 정문 PTZ-01 · BulletCam1 · 별관 BulletCam5 — 전에는 이름순) |
| S1-08-row 선택 · 초점 | 선택 행 | 있음 | — | — | — | sel · 초점 1px ac | — | — | 고침 | 초점 테두리 새로(디자인 시스템 '선택과 포커스를 따로'). 시험 `FocusedRowHasAccentRing…`(초점 있으면 왼쪽 끝 픽셀 = ac, 없으면 sel) |
| S1-08-menu | 오른쪽 클릭 메뉴 | 있음(캔버스 밖) | — | — | 재생 · 녹화 다운로드… · 설정 · 진단 · 지도에서 보기 | 앱 메뉴 QSS | — | 꺼진 항목 툴팁 | 같음 | 권한 없으면 비활성 + "권한: X 필요" |

## 2-1. DCLogic 처리기 대조(Main.dc.html 중 트리)

| 처리기 · 상태 | 캔버스 동작 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|
| `treeModes[].pick` → `setState({tree: 'region'\|'group'\|'all'})` | 누른 칸만 `.on`, 행 = `trees[tree]` | `S1-08-mode-*` 클릭 → `setMode` → 세그먼트 · 행 다시 만들기 | 됨 | `CanvasTreeModeHandlersSwitchSegmentAndRows` |
| 처음 상태 `tree: 'region'` | 지역 칸 켜짐 | `Mode::Region` · `S1-08-mode-region` checked | 됨 | 같은 시험 |
| `lock: true`(상태 보기 '조작 잠금') → `treeStyle + dim` | 트리 opacity 0.45 · 누름 막힘(pointer-events:none) | 덮개 `S1-18` 이 뜨면 `setControlLocked(true)`(불투명도 0.45 · 속성 controlLocked), 덮개가 지워지면 되돌림. 잠긴 동안 트리 스스로 앱 이벤트 필터로 누름 · 끌기 · 휠 · 키 · 메뉴 · 툴팁을 버린다 — 떼어 낸(떠 있는) 도크 창에는 주 창 덮개가 없기 때문 | 됨 | `ControlLockCoverDimsTreeUntilRemoved` · `RealControlLockBlocksFloatingDockTree`(실제 LockManager) · 그림 Main-lock-after |
| `fo: 'switching'`(상태 보기 '서버 전환 중') | 트리 그대로(전역 배너 S1-17) | 트리 위 전환 띠 + 상태 '모름' · 개수 –/n · 목록 · 끌기 유지 | 됨(4절 차이) | `ServerSwitchingBandClearsStatesUntilReload` |
| 상태 필터 칩(캔버스는 처리기 없음 · 장식) | — | 화면 표대로 누르면 거르기, 같은 칩 다시 = 전체, [전체] = 풀기 | 됨 | `SearchFilterChipsAndSse` |
| 행(캔버스는 처리기 없음) | — | 클릭 · Ctrl · Shift 선택 · 끌기(폴더 = 빈 칸부터) · 더블클릭 · Enter · 오른쪽 클릭 | 됨 | `MultiSelectAndFolderDrag…` · `DoubleClickAndContextMenu…` · `Keyboard…` |
| `?` 도움말(heading "카메라 트리") | 제목 · 안내 · 자세히 | 같은 제목 · 같은 안내 · 캔버스 자세히 + 구현이 더한 것 | 됨 | 눈 대조 |

## 3. 화면 상태 대조표

| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 평상 | 가짜 REST(지역 10 · 카메라 11 · 그룹 3 · 진단 · 이벤트) | 같음 | 고침 | img/camera_tree/Main-region-before.png → Main-region-after.png · Main-region-light-after.png · Main-group-after.png |
| 불러오는 중 | 첫 reload 응답 전(`ScreenState::showLoading`) | 같음(공용 자리표시) | 같음 | 시험 `loaded()` 가 Loading → 다른 상태를 기다림 |
| 빈 상태 | 카메라 0대 = "등록된 카메라가 없습니다" + [카메라 추가](camera.add) · 검색/필터 0건 = "맞는 카메라가 없습니다" | — | 고침 | `CameraListErrorsEmptyAndTransientFailure` · `SearchFilterChipsAndSse`. [카메라 추가]는 camera.manage 가 없으면 숨기지 않고 꺼짐 + 툴팁 "권한: 카메라 관리 필요" — `EmptyStateAddCameraNeedsCameraManage` |
| 오류 | 5xx · 연결 실패 = 오류 카드 + [다시 시도]. 한 번 받은 뒤의 일시 오류(목록 · 그룹 · 지역 · 이벤트 상태)는 직전 값을 흐리게(0.45) 남기고 띠에 "… 새로 받지 못했습니다 — 원인. 흐린 값은 이전 값입니다." + [다시 시도]. 진단을 못 받은 카메라 = '모름' | — | 고침 | `CameraListErrorsEmptyAndTransientFailure` · `FailedStateRefreshIsShownNotSilentlyStale` · 그림 Main-error-after.png(캔버스에 오류 상태 보기가 없어 평상과 나란히) |
| 권한 없음 | 403 = 권한 없음 카드 · 카메라별 LIVE 없음 = 빗금 점 · 끌기 제외 · 메뉴 비활성 + 툴팁 | — | 같음 | `GlobalPermissionGatesSettingsAndDiagnostics` 등 |
| 서버 전환 중 | `setSwitching(true)` | 다름(4절) | 남김 | Main-switching-after.png |
| 저장 실패 | 트리는 저장하지 않는다(배치 저장은 그리드 · LayoutSync) | 해당 없음 | — | |
| 조작 잠금(S1-18) | 덮개 `S1-18` | 같음 | 고침 | Main-lock-after.png |
| 서버 준비 중(그룹 · 지역 API 없음) | 404 → 그 모드만 서버 준비 중 | — | 같음 | `LoadsStatesAndGroupModeAloneIsServerPending` |

위험 동작: 트리에는 되돌릴 수 없는 동작이 없다(끌어 놓아 칸을 바꾸는 것은 그리드의 10초 되돌리기 토스트 · Ctrl+Z — S1-09/S1-13 카드).

## 4. 남긴 차이와 이유

| 요소 ID | 차이 | 이유 |
|---|---|---|
| S1-08-head | 제목 "카메라" 15px(t-md) — 캔버스 13px | 디자인 시스템 4절 "패널 제목 = t-md". 공용 부품 `SectionHeader(Level::Panel)` 를 따른다. 공용 부품 → SectionHeader: 도크 패널 제목 크기를 캔버스 .ph(13/600)에 맞출지 결정 요청 |
| S1-08 | 도크 제목 줄("카메라" · 떼기 · 닫기)이 머리 위에 한 줄 더 있다 | 공용 부품 → MainWindow::addDock: 캔버스에는 도크 제목 줄이 없다(머리가 곧 제목). 제목 줄 숨김 · 떼기/닫기를 머리로 옮길지 요청 |
| S1-08-switching | 캔버스는 전환 중에도 트리 점을 그대로 둔다 — 클라이언트는 띠를 보이고 상태를 '모름'(회색 점) · 개수 –/n | 타일이 같은 때 "… 확인 중"(REC 를 보이지 않음)인 것과 맞춘다 — 옛 노드의 녹화 상태를 사실처럼 보이지 않게(공통 규칙 '연결됨 ≠ 녹화됨') |
| S1-08-row(카메라) | 이벤트 판정 = 확인 안 된 심각(severity 3) 이벤트(24시간) | 캔버스의 '모션' 같은 정보 이벤트는 실시간 이벤트 패널 · 타일(⚑ 모션)이 맡는다. 서버 이벤트 계약(`/events?acked=false&severity=`)에 맞춘 판정 |
| 데이터 | 개수 46/48 · 12 등 숫자 · 카메라 이름 | 가짜 서버 데이터(11대)라 숫자만 다르다 |

## 5. 전후 이미지
- img/camera_tree/Main-region-before.png(고치기 전) · Main-region-after.png · Main-region-light-after.png · Main-group-after.png ·
  Main-switching-after.png · Main-lock-after.png · Main-error-after.png(3차에 모두 다시 만듦)
- 라이트 비교는 `-State '{\"theme\":\"light\"}'` 처럼 따옴표를 이스케이프해야 한다 — powershell -File 이 큰따옴표를 지워
  캔버스가 다크로 그려진다(2차 Main-region-light-after.png 의 왼쪽은 다크였다).

## 6. 스토리보드 SB 흐름 · 시나리오
- SB1 컷 1 "폴더 끌어 놓기"(S1-08 · S1-13) → apps/nvr-client/e2e/scenarios/s1-camera-tree-drag.json(그대로 — 카메라 하나 · 여럿 · 그룹 폴더 → 빈 칸부터)
- S1-08 검색 · 필터 · 모드 · 메뉴 → apps/nvr-client/e2e/scenarios/s1-camera-tree-search.json(고침 — 칩이 캔버스 넷으로 바뀌어 끊김 · 녹화 안 됨 · 이벤트 칩 단계로)
- 둘 다 이번에는 돌리지 않았다(헤디드 E2E 는 공용 잠금 · 실서버가 필요).
