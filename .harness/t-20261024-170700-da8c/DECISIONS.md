# 결정 기록 — c1 화면 기반

## 1. 라이브 페이지를 언제 · 누가 만드나(로그인 뒤 installLive 로 옮길지)
- options: (a) AppController 생성자에서 지금처럼 만들고 위젯 코드만 screens/live/live_page 로 옮김 · (b) 로그인 뒤 installLive 가 만들게 함
- chosen: (a)
- why: "동작은 그대로, 기존 시험 통과" — 로그인 전 캐시 레이아웃 표시 · activeGrid() · 분리 창(WindowManager 의 makeGrid)과 단축키(tile.select.* 등)가 생성자 시점의 라이브 페이지에 기대고 있다. installLive 는 빈 본문으로 두고 c6 이 live_page.{h,cpp} 와 install.cpp 를 맡는다.
- effect: 그리드 생성(makeGrid — 오버레이 · 카메라 이름 · 녹화 상태)은 분리 창과 같아야 해서 AppController 에 남고 LivePage 는 공장 함수로 받는다. 바꾸려면 LivePage 생성 위치만 installLive 로 옮기면 된다(AppController::tabBar/activeGrid 가 nullptr 를 견디게).

## 2. 하단 패널 자리의 모양
- options: (a) 아래 QDockWidget(창 폭 전체) · (b) 중앙을 세로 QSplitter 로 나눠 작업 공간 화면 아래에 둠(중앙 폭만)
- chosen: (b) — `centralSplit`(QSplitter) = `workspaceStack` 위 + `bottomPanel`(QStackedWidget) 아래, 작업 공간마다 하나, 없으면 숨김
- why: 와이어프레임 S1 의 타임라인은 그리드 아래 · 좌우 도크 사이에 있다. 기존 `workspaceStack` 이름 · 동작은 그대로라 셸 시험이 그대로 통과한다.
- effect: 하단 패널을 떼어 내는 기능은 없다. 필요하면 MainWindow::setBottomPanel 을 도크로 바꾸면 된다(ScreenHost API 는 그대로).

## 3. addLeftDock/addRightDock 와 기존 빈 도크(dockLeft · dockRight)
- options: (a) 기존 빈 도크에 위젯을 넣고 objectName 을 id 로 바꿈 · (b) 새 도크(objectName = id)를 만들고 같은 영역 도크끼리 탭으로 겹치며, 빈 기본 도크는 숨김
- chosen: (b)
- why: E2E 는 objectName(요소 ID)으로 찾는다 — 도크마다 id 가 있어야 한다. 기존 leftDock()/rightDock() 공개 API 와 셸 시험(objectName "dockLeft")을 깨지 않는다.
- effect: 기본 도크는 화면이 그 영역에 도크를 넣는 순간 숨는다. 같은 id 로 다시 부르면 내용을 바꾼다.

## 4. 별도 창(addToolWindow)의 동작 id
- options: (a) 화면 카드가 동작을 미리 등록하고 addMenuAction · (b) ScreenHost 가 "window.tool.<id>" 동작을 등록하고 "창" 메뉴에 넣음
- chosen: (b) — `ScreenHost::toolWindowActionId(id)` 로 알 수 있다
- why: 계약은 addToolWindow 를 '"창" 메뉴의 분리 가능한 별도 창' 이라 했고 동작 id 를 정하지 않았다. 카드마다 같은 코드를 되풀이하지 않게 기반이 맡는다.
- effect: 동작 이름 = 창 제목, 기본 키 없음(사용자가 단축키 화면에서 붙일 수 있음). 창은 주 창을 부모로 둔 최상위 창이라 다른 모니터로 옮길 수 있고, 닫으면 숨기만 한다.

## 5. 메뉴를 어떻게 쌓나(AppBar 를 고칠 수 없음)
- options: (a) AppBar 에 메뉴 줄을 새로 만듦(ui/app_bar.* 는 이 카드 범위 밖) · (b) 기존 주 메뉴(햄버거) 안에 기존 항목 → 메뉴 이름별 하위 메뉴(menu_<이름>, 항목 있는 것만, 순서 = 파일 … 도움말) → 종료
- chosen: (b)
- why: "기존 항목 유지" + 고칠 수 있는 파일은 AppController 뿐이다. ScreenHost::menuChanged 가 나면 다시 만든다.
- effect: 와이어프레임 C-AppBar 의 가로 메뉴 줄(파일 · 보기 …)은 AppBar 를 맡는 카드가 `ScreenHost::menuActions(name)` 으로 그대로 그릴 수 있다.

## 6. 설정 작업 공간을 언제 보이나 · 처음 열 페이지
- options: (a) 늘 목록 + 오른쪽 화면 · (b) 첫 addSettingsPage 때 '준비 중' 자리 표시를 목록 + 스택으로 바꾸고, 작업 공간을 처음 열면 목록의 첫 페이지를 엶
- chosen: (b)
- why: "'준비 중' 자리 표시는 남겨 둔다(설치되지 않은 페이지)" — 페이지가 하나도 없으면 설정도 '준비 중'. 빈 오른쪽을 보이지 않는다.
- effect: 목록 순서 = 묶음(group)의 첫 등록 순서 → 그 안의 등록 순서. 모르는 페이지의 settings.open 은 설정 작업 공간으로만 가고 상태 표시줄에 "준비 중".

## 7. 새 아이콘 SVG 를 더할 수 없음(res/icons 는 이 카드 범위 밖)
- options: (a) 배지 · 오류 줄에 쓸 Phosphor 아이콘(warning · check-circle-fill · info · bookmark-simple-fill)을 res/icons 에 더함 · (b) 이름만 정해 두고 파일이 없으면 글자만 보임
- chosen: (b)
- why: 쓸 수 있는 경로에 res/icons 가 없다. 계약상 새 아이콘은 그 화면 카드가 Phosphor 원래 이름으로 더한다.
- effect: 그 이름의 SVG 가 생기면 Badge(Gap · Ok · Info · Bookmark)에 저절로 아이콘이 붙는다. 지금 있는 아이콘(record-fill · circle · flag-fill · triangle-fill · x-circle-fill · diamond-fill · arrows-clockwise)은 바로 보인다.

## 8. ui/kit 부품의 QSS 를 어디에 두나(ui/theme.cpp 는 범위 밖)
- options: (a) 앱 QSS 템플릿에 더함 · (b) 부품마다 `kit::setThemedStyle(위젯, 템플릿)` — {{토큰}} 치환 + themeChanged 에 다시 칠함
- chosen: (b). 버튼 세 종류는 이미 앱 QSS 에 있는 `kind` 속성(primary · ghost · danger)을 쓴다.
- why: 고칠 수 있는 파일 안에서 hex 없이 토큰만 쓰는 방법.
- effect: 나중에 앱 QSS 로 옮기려면 각 부품의 템플릿 문자열을 theme.cpp 로 옮기면 된다.

## 9. 'export' 모듈 폴더의 네임스페이스
- options: 화면 네임스페이스 규약 nvr::client::screens::<모듈> 에서 `export` 는 C++ 예약어라 쓸 수 없다
- chosen: install 함수는 모두 nvr::client::screens 에 둔다(installExport). 모듈 안 네임스페이스 이름은 c11 이 정한다(예: screens::exports).
- why: 기반이 정할 몫은 install 함수의 이름 · 위치뿐이다.
- effect: 없음 — c11 보고에 적어 두면 된다.
