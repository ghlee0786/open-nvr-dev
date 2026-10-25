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
| S1-08 | 트리 패널(도크 `cameraTree`) | 있음 | 왼쪽 도크 | 폭 260(최소 240) | — | 바탕 pn | — | — | 고침(4차) | `sizeHint` 260 = 캔버스 flex-basis(전 240). 4차: 도크 제목 줄("카메라" · 떼기 · 닫기, 약 26px)을 없앴다 — 붙어 있는 동안 빈 제목 줄(이벤트 패널 도크와 같은 방식, install.cpp), 떠 있는 동안만 기본 제목 줄(옮기기 · 두 번 눌러 붙이기). 떼기 = 머리 두 번 누름(`detachRequested`, 도움말에 적음). 시험 `DockHasNoTitleRowAndHeadDoubleClickDetaches` |
| S1-08-head | 머리 "카메라 · n/m · ?" | 있음 | 맨 위 | 여백 10 · 12 · 아래 선 | 카메라 13px 600 · 연결/전체 12px | tx · 개수 tx3 · 선 ln | 오류 때 개수 흐림(0.45) | 있음(오른쪽 끝) | 고침(4차) | 1차: 아래 선 · tx3 개수 · tabular 숫자. 2차: 개수를 제목 바로 뒤(간격 8)로. 4차: 제목 15px(t-md) → 캔버스 .ph 13px · 600(이 패널의 제목 QLabel 글꼴만 바꿈 — 공용 SectionHeader 는 그대로). 시험 `CanvasMetrics…`(13 · DemiBold · 개수 12) |
| S1-08-modes | 지역 · 그룹 · 전체 세그먼트 | 있음 | 머리 아래 8 · 12 | 높이 31(선 1 + 안쪽 2 + 단추 25) · 균등 | 지역 그룹 전체 12.5px | 틀 bg/ln2 · 모서리 7/5 · 켜짐 acb/act 600 · 꺼짐 tx3 | — | — | 고침(2차) | 전: 높이 28 · 13px · 모서리 6/4 → 캔버스 .seg 31 · 12.5px · 7/5. 높이는 QSS(min/max-height)로 — 앱 QSS 가 polish 때 setFixedHeight 를 덮는다. 시험 높이 31 · 단추 25 |
| S1-08-search | 검색 칸 | 있음 | 8 · 12 | 폭 100% · 높이 31 | "이름 · IP 검색" | 입력 QSS(bg · ln3) | — | 툴팁(검색 범위 · Ctrl+Shift+F) | 고침(2차) | 1차: 자리 글 · 앞 돋보기 아이콘 뺌(캔버스에 없음). 2차: 높이 28 → 31(캔버스 .in 13px · 위아래 7, 초점 2px 선에서도 31). 시험 높이 31 |
| S1-08-filters | 상태 필터 칩 | 있음 | 검색 아래 · 줄 넘김 | 높이 21 · 좌우 9 · 간격 6 · 11.5px | 전체 · 끊김 n · 녹화 안 됨 n · 이벤트 n | 칩 ln2 · 끊김 rect · 녹화 안 됨 tx3 · 이벤트 evt · 켜짐 acb/ac/act · 직전 값 45% | ✕(x — 원 없는 x) · ○(circle) · ⚑(flag-fill) SVG 12 + 글자 | 칩마다 툴팁(직전 값이면 그 말) | 고침(4차) | 1차: 6칩 → 캔버스 4칩, 3 + 1 줄. 2차: 칩 직접 그림(높이 21). 4차: 끊김 기호 x-circle-fill(채운 원 안 x) → 캔버스 ✕ 와 같은 `x`. 일시 오류면 그 수가 직전 값이라 흐리게(목록 = 세 칩, 이벤트만 = 이벤트 칩) — 누를 수는 있다. 서버 전환 중 – · 꺼짐은 없앰(캔버스는 칩 그대로). 시험 `CanvasShape…`(iconName) · `CameraListErrors…` · `FailedStateRefresh…`(stale) |
| S1-08-switching | 서버 전환 중 띠 | 없음(4차에 뺌) | — | — | — | — | — | — | 고침(4차) | 캔버스 fo:'switching' 은 트리를 그대로 두고 전역 S1-17 배너만 띄운다 — 트리 안 띠 · '모름' 점 · –/n · 꺼진 칩을 모두 없앴다. 트리는 직전 값을 그대로 보이고, 전환 중에는 주기 갱신과 옛 노드로 보낸 응답만 버린다(끝나면 다시 읽기). 머리 개수 · 칩 툴팁에 "서버 전환 중 — 전환 뒤 다시 받습니다". 시험 `ServerSwitchingKeepsTreeLikeCanvasAndReloadsAfter` |
| S1-08-lockgap | 조작 잠금 띠 자리 | 있음(잠금 때만) | 머리 위 | 띠가 트리를 덮는 높이 | — | — | — | — | 고침(4차) | 잠금 띠 S1-18-bar 는 공용 잠금 모듈이 AppBar 아래에 겹쳐 놓는다(레이아웃을 밀지 않음) → '카메라 10/11' · ? 가 잘렸다. 트리가 띠의 전역 자리를 보고 덮인 높이만큼 맨 위 빈 줄을 넣어 머리 · 목록을 띠 아래로 민다(캔버스: 띠가 레이아웃 안). 떼어 낸 창이면 0. 시험 `RealControlLockKeepsHeadBelowBar…`(머리 · 개수 위끝 ≥ 띠 아래끝) · 대조 잠금 장면 |
| S1-08-screenlock | 화면 잠금 덮개 | 있음(화면 잠금 때만) | 트리 전체 | 트리 크기 | 화면 잠김 · 주 창에서 잠금을 풉니다 | bg · tx3 | 자물쇠(lock-simple) + 글자 | — | 고침(4차) | 화면 잠금(S0-lock, 불투명)은 주 창만 덮어 떼어 낸 트리 창이 이름 · 상태를 다 보였다. 덮개 S0-lock 이 뜨면 트리가 스스로 불투명 덮개로 가리고 입력을 버린다. 시험 `ScreenLockCoversFloatingDockTreeUntilUnlocked`(덮개 = 트리 크기 · 점 자리 픽셀 = bg · 실제 S0-06 해제 뒤 다시 보임) |
| S1-08-list | 행 목록 | 있음 | 나머지 · 위 선 ln | 행 28 | — | 바탕 pn · 위 선 ln | — | — | 고침(2차) | 1차 대조표의 '같음'은 틀렸다 — 스크롤 영역 viewport · 행 묶음(S1-08-rows)이 앱 바탕 bg 였다(다크 #0B0E12 · 라이트 #EDF0F4 ↔ 캔버스 pn). viewport(`S1-08-viewport`) · 행 묶음에 pn. 시험 `CanvasMetrics…` 가 행 아래 빈 곳 픽셀 = pn(다크 · 라이트) |
| S1-08-row(폴더) | 폴더 행 | 있음 | 들여쓰기 12 + 16×깊이 · 간격 7 | 28 | 이름 12.5px · 개수 | 이름 tx 400 · 삼각형 · 개수 tx4 | ▾ ▸ 그림 삼각형 | 툴팁(대수 · 가장 급한 상태) | 고침(4차) | 전: 상태 점 · 500 굵기 → 점 없음 · 400. 2차: 12.5px · 간격 7. 3차: 삼각형 ▾ 5×3 · ▸ 4×5. 4차: 그룹 보기의 '그룹 없음' 폴더를 뺐다(캔버스 trees.group = 그룹 폴더뿐 — 그룹 없는 카메라는 지역 · 전체 보기에서, locate 는 전체 보기로). 개수 태그는 4절(101호) |
| S1-08-row(카메라) | 카메라 행 | 있음 | 들여쓰기 12 + 16×깊이 · 간격 7 | 28 | 이름 12.5px · 태그(PTZ · 녹화 안 됨 · 끊김) | 점 ok/ev/rec · 빈 점 tx4 · 끊김 글 tx3 · 태그 tx4/rect | 점 + 태그 글자, 이벤트 = ⚑(flag-fill evt) | 툴팁(상태 · 경로) | 고침(4차) | 전: 태그 '알람' → ⚑. 2차: 그룹 안 순서 = members. 4차: ⚑ 판정을 '확인 안 된 심각(severity 3)' → '확인 안 된 이벤트 모두'(캔버스 로비 DomeCam1 = ▲ '모션 감지'에도 ⚑, 칩 '⚑ 이벤트 3' = 확인 안 된 것 수). 주기 갱신 `/events?acked=false`(severity 없음) · SSE event 는 acked:true 만 뺀다. 일시 오류 때 직전 값 흐림(목록 = 행 전체, 이벤트만 = 그 행의 점 · ⚑) — 속성 stale |
| S1-08-row 선택 · 초점 | 선택 행 | 있음 | — | — | — | sel · 초점 1px ac | — | — | 고침 | 초점 테두리 새로(디자인 시스템 '선택과 포커스를 따로'). 시험 `FocusedRowHasAccentRing…`(초점 있으면 왼쪽 끝 픽셀 = ac, 없으면 sel) |
| S1-08-menu | 오른쪽 클릭 메뉴 | 있음(캔버스 밖) | — | — | 재생 · 녹화 다운로드… · 설정 · 진단 · 지도에서 보기 | 앱 메뉴 QSS | — | 꺼진 항목 툴팁 | 같음 | 권한 없으면 비활성 + "권한: X 필요" |

## 2-1. DCLogic 처리기 대조(Main.dc.html 중 트리)

| 처리기 · 상태 | 캔버스 동작 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|
| `treeModes[].pick` → `setState({tree: 'region'\|'group'\|'all'})` | 누른 칸만 `.on`, 행 = `trees[tree]` | `S1-08-mode-*` 클릭 → `setMode` → 세그먼트 · 행 다시 만들기 | 됨 | `CanvasTreeModeHandlersSwitchSegmentAndRows` |
| 처음 상태 `tree: 'region'` | 지역 칸 켜짐 | `Mode::Region` · `S1-08-mode-region` checked | 됨 | 같은 시험 |
| `lock: true`(상태 보기 '조작 잠금') → `treeStyle + dim` | 트리 opacity 0.45 · 누름 막힘(pointer-events:none) · 띠가 레이아웃 안이라 트리가 내려감 | 덮개 `S1-18` 이 뜨면 `setControlLocked(true, S1-18-bar)`(불투명도 0.45 · 속성 controlLocked · 띠가 덮는 만큼 S1-08-lockgap), 덮개가 지워지면 되돌림. 잠긴 동안 트리 스스로 앱 이벤트 필터로 누름 · 끌기 · 휠 · 키 · 메뉴 · 툴팁을 버린다(떼어 낸 창 포함) | 됨 | `ControlLockCoverDimsTreeUntilRemoved`(불투명도 = 0.45) · `RealControlLockBlocksFloatingDockTree` · `RealControlLockKeepsHeadBelowBarAndUnlocksByPassword`(머리 겹침 없음 · 0.45 · 실제 해제 길) · 그림 Main-lock-after |
| `doUnlock` → `lock: false` | dim 걷힘 | 띠의 비밀번호 → [잠금 해제] → POST /auth/unlock → LockManager::clear() → 덮개 deleteLater → 트리 되돌림(효과 · 빈 줄 · 입력) | 됨 | `RealControlLockKeepsHeadBelowBarAndUnlocksByPassword`(가짜 서버 로그인 · unlock 1회 · 머리 제자리 · 누름 됨) |
| 화면 잠금(S0-lock, 캔버스 잠금 화면) | 영상 · 목록이 보이지 않음 | 덮개 `S0-lock` 이 뜨면 `setScreenLocked(true)` = 불투명 덮개 S1-08-screenlock + 입력 버림, 실제 S0-06 해제로 걷힘 | 됨 | `ScreenLockCoversFloatingDockTreeUntilUnlocked` |
| `fo: 'switching'`(상태 보기 '서버 전환 중') | 트리 그대로(전역 배너 S1-17) | 트리 그대로(행 · 점 · 개수 · 칩 · 필터), 주기 갱신 · 늦은 응답만 버림, 끝나면 다시 읽기 | 됨 | `ServerSwitchingKeepsTreeLikeCanvasAndReloadsAfter` · 그림 Main-switching-after |
| 상태 필터 칩(캔버스는 처리기 없음 · 장식) | — | 화면 표대로 누르면 거르기, 같은 칩 다시 = 전체, [전체] = 풀기 | 됨 | `SearchFilterChipsAndSse` |
| 행(캔버스는 처리기 없음) | — | 클릭 · Ctrl · Shift 선택 · 끌기(폴더 = 빈 칸부터) · 더블클릭 · Enter · 오른쪽 클릭 | 됨 | `MultiSelectAndFolderDrag…` · `DoubleClickAndContextMenu…` · `Keyboard…` |
| `?` 도움말(heading "카메라 트리") | 제목 · 안내 · 자세히 | 같은 제목 · 같은 안내 · 캔버스 자세히 + 구현이 더한 것 | 됨 | 눈 대조 |

## 3. 화면 상태 대조표

| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 평상 | 가짜 REST(지역 10 · 카메라 11 · 그룹 3 · 진단 · 이벤트) | 같음 | 고침 | img/camera_tree/Main-region-before.png → Main-region-after.png · Main-region-light-after.png · Main-group-after.png |
| 불러오는 중 | 첫 reload 응답 전(`ScreenState::showLoading`) | 같음(공용 자리표시) | 같음 | 시험 `loaded()` 가 Loading → 다른 상태를 기다림 |
| 빈 상태 | 카메라 0대 = "등록된 카메라가 없습니다" + [카메라 추가](camera.add) · 검색/필터 0건 = "맞는 카메라가 없습니다" | — | 고침 | `CameraListErrorsEmptyAndTransientFailure` · `SearchFilterChipsAndSse`. [카메라 추가]는 camera.manage 가 없으면 숨기지 않고 꺼짐 + 툴팁 "권한: 카메라 관리 필요" — `EmptyStateAddCameraNeedsCameraManage` |
| 오류 | 5xx · 연결 실패 = 오류 카드 + [다시 시도]. 한 번 받은 뒤의 일시 오류는 직전 값을 흐리게(0.45) 남기고 띠에 "… 새로 받지 못했습니다 — 원인. 흐린 값은 이전 값입니다." + [다시 시도]. 흐리는 범위 = 그 값이 보이는 곳 모두: 목록(카메라 · 이 모드의 지역/그룹) = 행 · 머리 개수 · 상태 칩 수, 이벤트 상태만 = ⚑ 행의 점 · ⚑ · 이벤트 칩. 조작(고르기 · 끌기 · 더블클릭 · 메뉴)은 막지 않는다 — ScreenState 가 끈 목록을 트리가 다시 켠다. 진단을 못 받은 카메라 = '모름' | — | 고침(4차) | 3차는 목록 전체를 setEnabled(false) 로 막았고(이벤트만 실패해도), 개수 · 칩 수는 흐리지 않았다. `CameraListErrorsEmptyAndTransientFailure`(행 · 개수 · 칩 stale, 개수 효과 0.45, 행 그림 밝기 < 평소 80%, 누름 · 끌 MIME 됨) · `FailedStateRefreshIsShownNotSilentlyStale`(이벤트만: ⚑ 행 · 이벤트 칩만 stale, 여러 개 고르기 · 끌 MIME · 더블클릭 됨) · 그림 Main-error-after.png · Main-error-events-after.png(캔버스에 오류 보기가 없어 평상과 나란히) |
| 권한 없음 | 403 = 권한 없음 카드 · 카메라별 LIVE 없음 = 빗금 점 · 끌기 제외 · 메뉴 비활성 + 툴팁 | — | 같음 | `GlobalPermissionGatesSettingsAndDiagnostics` 등 |
| 서버 전환 중 | `setSwitching(true)` | 같음(트리 그대로 — 배너 S1-17 은 live 화면 몫이라 이 대조 창에는 없다) | 고침(4차) | Main-switching-after.png |
| 저장 실패 | 트리는 저장하지 않는다(배치 저장은 그리드 · LayoutSync) | 해당 없음 | — | |
| 조작 잠금(S1-18) | 실제 LockManager 덮개 `S1-18` | 같음(흐림 0.45 · 머리가 띠 아래 — 잘림 없음) | 고침(4차) | Main-lock-after.png |
| 화면 잠금(S0-lock) · 떼어 낸 트리 | 실제 LockManager `lockScreen()` | 같음(트리가 가려짐) | 고침(4차) | 시험만(떠 있는 창은 주 창 그림에 없다) |
| 서버 준비 중(그룹 · 지역 API 없음) | 404 → 그 모드만 서버 준비 중 | — | 같음 | `LoadsStatesAndGroupModeAloneIsServerPending` |

위험 동작: 트리에는 되돌릴 수 없는 동작이 없다(끌어 놓아 칸을 바꾸는 것은 그리드의 10초 되돌리기 토스트 · Ctrl+Z — S1-09/S1-13 카드).

## 4. 남긴 차이와 이유

3차까지 남겨 두었던 차이(제목 15px · 도크 제목 줄 · 전환 중 띠/'모름' · 끊김 칩 x-circle-fill · '그룹 없음' 폴더 · ⚑ = 심각만)는
4차에 모두 캔버스대로 고쳤다(2절 · 2-1절). 남은 것:

| 요소 ID | 차이 | 이유 |
|---|---|---|
| S1-08-row(폴더) 101호 | 캔버스 `F(2, '101호', '▾')` 에는 개수 태그가 없고 클라이언트는 '1' | 캔버스 안에서 어긋난다 — 같은 1대짜리 102호(`F(2, '102호', '▸', '1')`)와 다른 폴더는 모두 개수를 단다. 화면 표 S1-08 '폴더 = 이름 + 개수' 를 따라 모든 폴더에 개수. 캔버스 쪽 누락으로 본다(와이어프레임 담당 확인 요청) |
| S1-08-screenlock | 캔버스에 떼어 낸 트리 창 · 그 잠금 그림이 없다 | 캔버스 밖 상태 — 화면 잠금 규칙(영상 · 목록을 가림)을 따른다 |
| 데이터 | 개수 46/48 · 12 등 숫자 · 카메라 이름 | 가짜 서버 데이터(11대)라 숫자만 다르다 |
| (주 창) | 오른쪽 위 빈 도크 · '라이브 — 준비 중' | 대조 창에는 트리만 설치했다(다른 화면은 그 카드 몫) |

## 5. 전후 이미지
- img/camera_tree/Main-region-before.png(고치기 전) · Main-region-after.png · Main-region-light-after.png · Main-group-after.png ·
  Main-switching-after.png · Main-lock-after.png · Main-error-after.png · Main-error-events-after.png(4차에 모두 다시 만듦 —
  4차 그림: 도크 제목 줄 없음 · 제목 13px · 잠금 때 머리가 띠 아래 · 오류 때 개수 · 칩 흐림 · 이벤트만 실패 = ⚑ · 이벤트 칩만 흐림 ·
  전환 중 트리 그대로 · 그룹 보기에 '그룹 없음' 없음)
- 이번 차수 대조: 잠금(띠 아래 '카메라 10/11' · ? 가 다 보임), 오류 두 장, 그룹, 평상 다크를 그림으로 직접 보았다.
- 라이트 비교는 `-State '{\"theme\":\"light\"}'` 처럼 따옴표를 이스케이프해야 한다 — powershell -File 이 큰따옴표를 지워
  캔버스가 다크로 그려진다(2차 Main-region-light-after.png 의 왼쪽은 다크였다).

## 6. 스토리보드 SB 흐름 · 시나리오
- SB1 컷 1 "폴더 끌어 놓기"(S1-08 · S1-13) → apps/nvr-client/e2e/scenarios/s1-camera-tree-drag.json(4차 고침 — 폴더 끌기를 그룹 모드
  '그룹 없음' 대신 지역 모드 폴더로: 그룹 보기에는 이제 그룹 폴더뿐이라 그룹 없는 데모에서는 비어 있다)
- S1-08 검색 · 필터 · 모드 · 메뉴 → apps/nvr-client/e2e/scenarios/s1-camera-tree-search.json(4차 고침 — 그룹 모드 = 빈 상태를 기다림)
- 둘 다 이번에는 돌리지 않았다(헤디드 E2E 는 공용 잠금 · 실서버가 필요).
