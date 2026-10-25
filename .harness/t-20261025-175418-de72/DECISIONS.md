# 결정 기록 — S1-08 카메라 트리(factory f-20261025-175157-cdd2 · c2)

## 1. 처음부터 다시 쓸까, 앞 시도(237ce2d · b3b9000)의 코드를 바탕으로 할까
- options: 새로 설계 / 앞 시도의 tree_model · camera_tree(행 위젯 방식)를 가져와 이번 요구에 맞게 고침
- chosen: 앞 시도를 바탕으로 고침(파일 이름 · 행 위젯 구조 · 끌기 지연 처리 유지)
- why: pattern: reuse. 앞 시도는 시험 흔들림이 아니라 다른 시험(onvif_sim 고정 포트)과 부하 때문에 되돌려졌고, 코드 자체는 검사 · E2E 를 통과했다.
- effect: 바뀐 점 — 루트 objectName `cameraTree`(계약), 필터 5종(온라인 · 오프라인 · 녹화 중 · 알람 · 권한 없음), 검색에 경로(지역 경로 · 그룹 이름), 다중 선택, 메뉴 설정 · 지도, `camera.locate`, 주기 갱신, 서버 전환 중 띠, 시험 폴더 `tests/screens_camera_tree`, 시나리오 `s1-camera-tree-*.json`. 시험은 모두 조건 대기.

## 2. 카메라 상태(온라인 · 녹화 중 · 알람)를 어디서 얻나 — 서버가 상태 SSE 를 아직 보내지 않는다
- options: (a) SSE 만 기다림(지금은 늘 '모름') / (b) 주기 갱신으로 `GET /cameras/{id}/diagnostics`(record · live 채널 상태) + `GET /events?acked=false&severity=3` / (c) 서버에 목록 필드 추가 요청만
- chosen: (b) + SSE(`camera_state` · `recording_state` · `event`)가 오면 바로 반영. 10초(`CameraTree::kRefreshMs`)마다 목록 · 상태를 다시 받는다.
- why: 목표가 "실시간 이벤트 또는 주기 갱신" 을 허용하고, 서버에 실제로 있는 API 만으로 상태를 보일 수 있다(pattern: verify — E2E 에서 녹화 중 아이콘을 실제로 확인).
- effect: 진단 API 는 `camera.manage` 가 있어야 답한다 — 없는 사용자는 SSE 가 오기 전까지 '모름'(회색). 카메라 수백 대면 10초마다 요청이 그만큼 나간다. 서버가 `GET /api/v1/cameras` 에 `camera_state` · `recording_state` 를 싣거나 상태 SSE 를 보내면 `refreshStates()` 를 줄이면 된다(서버 쪽 변경 필요 — 이 카드 범위 밖).

## 3. '알람' 의 기준
- options: S16 알람 API(서버에 없음) / 확인 안 된 심각(severity 3) 이벤트 / 최근 이벤트 n분
- chosen: 최근 24시간(`kAlarmWindowUs`)의 확인 안 된 severity 3 이벤트가 있는 카메라 + SSE `event`(severity ≥ 3). 확인되면 다음 갱신에서 풀린다.
- why: 서버에 알람 목록 API 가 없고, 이벤트 검색(S6)의 '◆ 심각' 과 같은 기준이라 사용자가 같은 뜻으로 읽는다(pattern: follow-recommended).
- effect: S16(c7)이 알람 API 를 쓰게 되면 `refreshStates()` 의 이벤트 요청을 그것으로 바꾼다.

## 4. 오른쪽 클릭 메뉴 항목
- options: 목표의 네 개(재생 · 설정 · 진단 · 지도에서 보기)만 / 설계 문서 S23 의 '트리 오른쪽 클릭 → 녹화 다운로드' 도
- chosen: 다섯 개 — 재생(PLAYBACK) · 녹화 다운로드…(EXPORT, `download.open {cameras, from_us, to_us}`) · 설정(camera.manage) · 진단(camera.manage) · 지도에서 보기(LIVE). 권한이 없으면 비활성 + 툴팁 "권한: X 필요", 여러 대를 고르면 한 대용 항목은 비활성 + "카메라 하나를 고르면 됩니다".
- why: 설계 문서 S23 진입점 표가 트리 오른쪽 클릭을 들고, 계약의 c4 의도 인자 그대로라 c4 가 늦게 합쳐져도 '준비 중' 으로 동작한다(pattern: broad).
- effect: 빼려면 `CameraTree::contextMenu` 의 `download` 항목만 지운다.

## 5. 설정 메뉴가 그 카메라를 열지 못한다
- options: 이 카드에서 S10 을 직접 부름(계약 위반) / `settings.open {page:'camera', camera}` 만 부름
- chosen: `settings.open {page:"camera", camera:<id>}` 를 부른다.
- why: 화면끼리는 의도로만 연다(계약). 지금 `ScreenHost` 의 `settings.open` 처리기는 `page` 만 보고 `camera` 는 버린다.
- effect: **다른 곳 변경 필요** — `apps/nvr-client/src/screens/screen_host.cpp` 의 `settings.open` 처리기(또는 S10 install)가 `args.camera` 를 `CameraSettingsPage::setCamera` 에 넘겨야 그 카메라가 열린다. 이 카드의 쓰기 범위 밖이라 고치지 않았다.

## 6. 그룹 모드에서 어느 그룹에도 없는 카메라
- options: 숨김(앞 시도) / "그룹 없음" 폴더에 모음
- chosen: "그룹 없음" 폴더(지역 모드의 "지역 없음" 과 같은 방식)
- why: 어느 모드에서도 모든 카메라를 찾아 끌 수 있어야 하고, `camera.locate` 가 그룹 모드에서도 카메라를 고를 수 있다(pattern: broad).
- effect: 숨기려면 `buildRows` 의 `Mode::Group` 에서 `loose` 폴더를 빼면 된다.

## 7. 주기 갱신의 일시 오류(연결 실패 · 5xx)
- options: 오류 화면으로 바꿈 / 앞서 받은 목록을 그대로 둠
- chosen: 한 번이라도 받은 목록이 있으면 그대로 둔다. 처음 불러오기 실패만 오류 + 다시 시도. 403 · 404 는 그대로 권한 없음 · 서버 준비 중.
- why: 10초마다 다시 받으므로 한 번의 실패로 트리가 사라지면 끌어 놓기 도중에 화면이 흔들린다. 진짜 연결 끊김은 세션이 Reconnecting 으로 가서 '서버 전환 중' 띠가 알린다.
- effect: `CameraTree::onLoaded` 의 `take` 한 곳.

## 8. 서버 전환 중 표시
- options: 상태 틀(ScreenState)을 불러오는 중으로 바꿈 / 목록은 남기고 띠 + 상태 '모름'
- chosen: 목록 · 끌어 놓기는 그대로 두고 `S1-08-switching` 띠("⟳ 서버 전환 중 · 상태는 전환 뒤 다시 받습니다")를 보이며 상태를 지운다(점이 회색). 루트 속성 `treeState=switching`. 전환이 끝나면(sessionRestored) 다시 읽는다.
- why: 설계 S1-17 은 전환 중에도 레이아웃을 유지한다. 옛 노드의 상태를 그대로 보이면 틀린 정보다.
- effect: `CameraTree::setSwitching`.

## 9. E2E 에서 다중 선택 · 그룹 끌기
- options: 드라이버를 고쳐 Ctrl+클릭 지원(쓰기 범위 밖) / 키보드 Shift+아래로 다중 선택 · 데모의 "그룹 없음" 폴더를 그룹 모드 폴더로 끌기
- chosen: 뒤의 것. 드라이버 `key` 는 행 위젯에 보내므로 행이 키를 트리로 넘긴다.
- why: `src/e2e/**` 는 고칠 수 없고, 데모 데이터에는 그룹이 없다(그룹을 만들면 다른 시나리오의 데모 데이터가 바뀐다).
- effect: 진짜 그룹 끌기는 오프스크린 시험(`MultiSelectAndFolderDragMimeFillGridFromEmptyCells` · 모델 시험)이 본다.

## 10. 드래그 시나리오가 다른 카드(c3 타일 상태)의 objectName 에 기댄다
- options: 타일 대신 `livePage` 로 끌고 화면만 찍음 / 계약대로 `S1-10-<r>-<c>` 칸에 끌고 `tileState` 확인
- chosen: 계약대로(`S1-10-r-c` · `tileState`). 이 브랜치의 TileWidget 에는 아직 그 objectName · 속성이 없어(c3 가 더한다) 여기서는 `s1-camera-tree-drag` 가 9단계(`S1-10-3-3` 대기)에서 멈춘다.
- why: 목표가 "타일 tileState 확인" 을 요구하고 계약이 그 이름을 정했다.
- effect: c3 가 합쳐지면 칸 이름은 맞는다. 다만 아래 11 때문에 실제 마우스 놓기가 그리드에 닿는지는 아직 확인하지 못했다.

## 11. 실제 마우스 끌기(SendInput)가 그리드에 놓이지 않는다 — 카드 범위 밖에서 고칠 일
- options: 트리 쪽에서 우회(예: 놓기를 의도로 대신함 — 계약 위반) / 확인한 사실만 기록하고 GridView · 드라이버 담당에 넘김
- chosen: 기록만 한다.
- why: 임시 진단(지금은 지움)으로 본 사실 — 트리 행의 누름 → 움직임이 80ms 안에 오고 `QDrag::exec` 가 카메라 MIME 으로 약 570ms 돌지만 결과가 `IgnoreAction` 이다. 3×3 빈 탭의 칸 한가운데(livePage 가운데)에 놓아도 같다. 그리드 쪽 놓기 처리는 오프스크린 시험(`MultiSelectAndFolderDragMimeFillGridFromEmptyCells` — 같은 MIME 을 GridView 에 dragEnter · drop 으로 넣으면 빈 칸부터 채움)에서 통과한다. 그래서 Windows OLE 놓기 대상 등록(GridView/주 창) 또는 드라이버 `native_drag_win.cpp` 의 입력 시간 쪽을 봐야 한다. 둘 다 `src/gridview/**` · `src/e2e/**` 로 이 카드가 고칠 수 없다. 앞 시도(237ce2d)의 `s1-tree-drag` 도 놓은 결과를 단언하지 않아 같은 문제가 드러나지 않았던 것으로 보인다.
- effect: **다른 곳 확인 필요** — GridView(`dragEnterEvent` 가 OLE 에서 불리는지)와 E2E 드라이버의 실제 마우스 끌기. 고쳐지면 `s1-camera-tree-drag.json` 이 그대로 돈다(c3 합류 후).

## 12. 추가 지시(a97b804 · d3001ef 를 옮겨 쓰고 되돌림 원인 시험만 고친다)와 이미 한 작업의 관계
- options: 그 커밋의 파일을 그대로 다시 올리고 바뀐 요구만 덧붙임 / 지금 구현을 유지하고 그 커밋과의 관계만 확인 · 기록
- chosen: 지금 구현 유지. `git rev-parse` 로 비교하니 a97b804 · d3001ef 는 237ce2d · b3b9000 을 main 에 합친 머지이고 카메라 트리 파일 6개(tree_model · camera_tree · install · 시험)가 한 글자도 다르지 않다 — 이번 작업은 처음부터 그 구현을 바탕으로 했다(결정 1).
- why: pattern: reuse. 그 커밋과 달라진 부분은 이번 목표 · 계약이 요구한 것(루트 이름 `cameraTree`, 필터 5종, 경로 검색, 다중 선택, 메뉴 설정 · 지도, `camera.locate`, 주기 갱신, 서버 전환 중, 시험 폴더 · 시나리오 이름)과 처음 실행에서 드러난 결함 수정뿐이다. 되돌림 원인(통합 검사의 부하 흔들림 · 시간 상한)에 대해서는 시험을 모두 조건 대기(`waitUntil`, 상한 15초) · 가짜 서버 빈 포트(`listen()`=0)로 썼고, 옛 시험의 기본 5초 `waitFor` 와 같은 상한이던 `qWaitForWindowExposed` 도 15초로 늘렸다. 상태 요청이 겹칠 때 앞 응답이 버려지던 것 · 목록이 반쯤 바뀐 채 다시 그려지던 것도 고쳤다(부하에서 흔들릴 수 있는 곳).
- effect: 옛 시험 파일 `tests/camera_tree/` 는 만들지 않는다(계약의 `tests/screens_camera_tree/`). 첫 되돌림의 직접 원인이던 `onvif_sim_tests` 고정 포트는 `tools/onvif-sim`(쓰기 범위 밖)이라 손대지 않았다 — 이번 전체 검사에서는 통과.
