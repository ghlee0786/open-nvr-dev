# 결정 기록 — t-20261026-100133-929c (메뉴 막대 9개 채우기)

## 1. 펼친 메뉴에 단축키를 어떻게 보이나(떼어진 단축키 포함)
- options: (a) 공용 QAction 의 text 에 탭 + 키를 붙인다 · (b) AppBar 가 펼칠 때 대리 QAction 을 만들어 그 글자에만 탭 + 키를 붙인다 · (c) QMenu 하위 클래스의 initStyleOption 을 고친다
- chosen: (b). 레지스트리가 applyState 때 QAction 동적 속성 `registryKey`(= key(id), `actions::kMenuKeyProperty`)를 남기고, `AppBar::fillMenu` 가 펼칠 때마다 mainMenu() 의 같은 이름 하위 메뉴를 대리 항목(아이콘 · 이름\t키 · enabled · checkable/checked, 누르면 원래 동작 trigger)으로 옮긴다.
- why: (a) 는 명령 팔레트 · 툴팁 · 다른 화면이 읽는 QAction::text 를 더럽힌다. (c) 는 QMenu 가 폭을 잴 때 initStyleOption 이 아니라 QAction::text/shortcut 을 직접 읽어 단축키 칸 폭이 틀린다. (b) 는 QMenu 기본 그리기 그대로 탭 뒤를 오른쪽 맞춤 칸으로 그리고 폭도 잰다. 펼칠 때마다 만들므로 S15 의 키 변경(keysChanged) · 범위 흐림이 다음 펼침에 바로 보인다. (pattern: follow-recommended · reuse)
- effect: 아랫줄 메뉴의 항목은 레지스트리 QAction 자신이 아니라 대리다(objectName 은 같다). 되돌리려면 `ui/app_bar.cpp` 의 `mirrorMenu` 를 `addActions(sub->actions())` 로 바꾸면 된다.

## 2. 메뉴 구성표의 모양과 화면 모듈 항목의 자리
- options: (a) 화면 모듈이 각자 addMenuAction 으로 넣게 한다 · (b) 한 곳의 표(app/menu_catalog)에 메뉴 → 묶음 → {id, 아이콘} 을 두고, 표에 없는 화면 모듈 항목은 표의 `kScreenItems`(@screen) 자리에 붙인다
- chosen: (b). 파일은 [내보내기 · 다운로드 · 반출 요청] | @screen | [잠금 · 로그아웃] | [종료] — 끝내기가 늘 맨 끝. 다른 메뉴는 @screen 이 맨 끝. 표와 겹치는 화면 모듈 항목(app.lock · export.*)은 표의 자리 하나에만.
- why: 목표가 "한 곳에 데이터로" 를 요구했고, 이미 addMenuAction 을 부르는 모듈(export · login · addToolWindow)을 고치지 않아도 된다. (pattern: reuse)
- effect: 항목 차례 · 묶음 · 아이콘은 `apps/nvr-client/src/app/menu_catalog.cpp` 만 고치면 된다.

## 3. "관리" 메뉴 항목(설정 페이지)을 어디서 등록하나
- options: (a) buildMenu 가 MainWindow::settingsPageIds() 를 읽어 그때그때 만든다 · (b) ScreenHost::addSettingsPage 가 addToolWindow 처럼 동작 `settings.page.<id>`("<페이지 이름>…")를 등록하고 "관리" 에 넣는다
- chosen: (b). `addMenuAction(menu, id, group)` 에 묶음 이름을 더해(설정 목록의 group) 관리 메뉴 안에서 설정 목록과 같은 묶음 · 차례로 구분선을 넣는다.
- why: 도구 창(window.tool.<id>)과 같은 관례이고, 설정 목록에 넣은 페이지만 메뉴에 생기므로 권한이 있어야 페이지를 넣는 감사(audit.view)는 메뉴도 저절로 따른다(기존 역할 규칙 그대로). 사용자가 S15 에서 이 동작에 키를 붙일 수도 있다. (pattern: reuse · follow-recommended)
- effect: 레지스트리에 settings.page.* 동작이 생겨 명령 팔레트 · 단축키 목록에도 보인다. 빼려면 addSettingsPage 의 등록 부분을 buildMenu 로 옮기면 된다.

## 4. 이전 결정 "메뉴를 넣지 않는다"(tests/app 의 하위 메뉴 2개 고정) 를 바꿈
- options: 그대로 둔다 · 바꾼다
- chosen: 바꾼다. 알람 콘솔 · E-map · 시스템 상태는 `window->addToolWindow` 대신 `host->addToolWindow` 로 등록해 "창" 메뉴에 나온다(각 install.cpp 의 "메뉴 단언이 풀리면 host->addToolWindow 로 바꾼다" 메모대로). audit · discovery · event_search · rules · playback · shortcuts install.cpp 와 live_screen.cpp(이전 작업 t-20261025-021735-4808 의 DECISIONS 14 "보기 메뉴에 아직 넣지 않는다") 주석은 "자리는 구성표가 정한다" 로 고쳤다.
- why: 목표가 그 가정에 기대는 주석 · 시험을 바꾸라고 했고, 창 메뉴에 "addToolWindow 로 등록된 도구 창들" 을 넣으라고 했다. (pattern: broad)
- effect: tests/screens_health 의 "창 메뉴 비어 있음" 단언은 "window.tool.health 하나" 로 바뀌었다. 메뉴로 열면 의도(system.health · alarm.console)가 하는 창 크기 키우기는 거치지 않는다(처음 크기는 창의 기본 크기).

## 5. 도움말 › 정보 · 파일 › 종료를 레지스트리에 넣나
- options: (a) 레지스트리 동작으로 등록 · (b) AppController 가 가진 일반 QAction(app.quit · help.about)
- chosen: (b). 정보는 QMessageBox::about(제품 이름 · 버전 NVR_PRODUCT_VERSION · 빌드 번호 · 커밋 12자). 이미 있는 정보 대화 상자가 없어서다.
- why: 목표가 "없는 기능을 새로 만들지 않는다" — 명령 팔레트 · 단축키 목록에 새 항목을 늘리지 않는다. 버전 값을 읽으려고 `apps/nvr-client/CMakeLists.txt` 의 nvrcli 링크에 `nvr_buildinfo`(INTERFACE, 헤더만) 한 줄을 더했다(이 파일 머리의 "카드는 고치지 않는다" 는 화면 카드 몫의 규칙이고, 이 작업은 조립 · 공용 부품 작업이다).
- effect: 두 항목은 단축키 칸이 비어 있다. 레지스트리로 옮기려면 registerDefaults 에 더하고 AppController 의 quit_ · about_ 를 지우면 된다.

## 6. 헤디드 스크린샷의 모양
- options: (a) 드라이버로 메뉴를 펼쳐 펼친 QMenu 와 창을 따로 grab · (b) OS 화면 캡처로 바 + 메뉴를 한 장에
- chosen: (a). 새 시나리오 `apps/nvr-client/e2e/scenarios/s0-menubar.json` 이 메뉴 k/9 를 차례로 click(Qt 이벤트) → 펼친 `menuBarMenu_<이름>` grab → Esc. 안내 창은 e2e.ps1 의 새 단계 필드 `overlay` 가 `scripts/e2e/overlay.ps1` 로 띄운다.
- why: 목표가 OS 마우스 · 키보드를 쓰지 말라고 했고, grab 은 위젯 그리기라 다른 창 · 안내 창에 가려져도 같은 그림이다. overlay.ps1 은 다른 작업 브랜치(t-20261026-074815-d80f)에 있던 것과 같은 내용으로 더했다(그 브랜치와 합쳐져도 충돌 없음).
- effect: 문서는 AppBar 한 장(창 grab 의 윗부분) + 메뉴 9장(`docs/designs/fidelity/img/menubar/`). 한 장으로 합치려면 grab 한 메뉴를 창 그림의 버튼 x 에 붙이는 후처리를 더하면 된다.

## 7. 메뉴 버튼 폭을 '&' 를 빼고 잴까(목표 문구) — 헤디드에서 글자가 줄어 그려짐
- options: (a) 목표대로 '&' 를 빼고 잰다 · (b) '&' 까지 넣고 잰다(그려지는 글자보다 '&' 한 자 폭만큼 넓다)
- chosen: (b). 처음에는 (a) 로 만들었으나 헤디드 실행(s0-menubar)에서 버튼이 "파…)" · "카메…C)" 처럼 가운데가 줄어 그려졌다. QToolButton 이 글자를 줄일지 정할 때 '&' 까지 재기 때문이다. (b) 로 바꾼 뒤 다시 돌려 "파일(F)" 전부와 F 밑줄이 보이는 것을 확인했다(docs/designs/fidelity/img/menubar/appbar.png).
- why: 목표의 의도(글자가 다 보이고 폭이 글자에 맞음)를 지키려면 (a) 는 실제로 깨진다. (pattern: verify)
- effect: 메뉴 버튼마다 '&' 한 자(약 8px)만큼 넓다. `ui/app_bar.cpp` 의 `fitTextWidth` 주석에 까닭을 적었다. 시험(fidelity AppBarTwoRowsLikeCanvas)은 "폭 ≥ '&' 포함 글자 + 좌우 여백" 을 본다.

## 8. 체크 항목(보낸 뒤 전체 화면)의 아이콘
- options: 아이콘을 둔다 · 두지 않는다
- chosen: 두지 않는다 — 헤디드에서 아이콘이 체크 표시 자리를 덮어 켜짐 여부가 보이지 않았다. 아이콘 칸은 같은 메뉴의 다른 항목 때문에 남아 글자 시작은 맞는다.
- why: 상태를 보이는 것이 먼저(디자인 시스템 — 색 · 모양만으로 상태를 숨기지 않는다). (pattern: verify)
- effect: `menu_catalog.cpp` 의 `window.send.fullscreen` 항목.
