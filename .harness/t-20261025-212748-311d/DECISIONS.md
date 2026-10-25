# 결정 기록 — c1 공용 부품 K1–K11 대조 · E2E 잠금 · 포트

## 1. E2E 잠금을 언제 잡나 — 스크립트 처음부터 vs 빌드 뒤(서버를 띄우기 전)부터
- options: (a) e2e.ps1 시작부터 끝까지 (b) 빌드(cmake)가 끝난 뒤 서버 · 카메라를 띄우기 직전부터 끝까지
- chosen: (b)
- why: 잠금의 목적은 실제 창 · 마우스 · 포트가 겹치지 않게 하는 것이고 빌드는 헤드리스라 겹쳐도 된다. 빌드(수 분~수십 분)까지 잡으면
  다른 카드가 그만큼 더 기다린다. 포트도 잠금을 잡은 뒤에 고른다(오래 기다리는 사이 다른 것이 쓸 수 있다). pattern: speed
- effect: scripts/e2e.ps1 의 `Enter-E2ELock` 호출 위치. 빌드까지 묶으려면 그 줄을 빌드 앞으로 옮기면 된다.

## 2. e2e-compare.ps1 -State 의 모양 — JSON 만 vs 상태 보기 이름도
- options: (a) 기존처럼 JSON 만(보드마다 상태 키를 알아야 함) (b) 캔버스 '상태 보기' 버튼 이름 · 공통 별칭(loading · empty · error ·
  denied · switching · savefail)도 받기
- chosen: (b) — '{' 로 시작하면 JSON(기존과 같음), 아니면 상태 보기 이름. 둘 다 쓰려면 JSON 에 "@view".
- why: 계약 (b) 가 "-State 로 상태 보기를 고를 수 있음을 보장" 이다. 보드마다 상태 키 이름(view · fo · mode …)이 달라 JSON 만으로는
  화면 카드가 보드 스크립트를 읽어야 한다. 런타임(dc-render.js)이 renderVals 의 {label, pick} 목록에서 이름으로 골라 pick() 을 부른다.
  없는 이름이면 있는 이름을 적고 종료 코드 1. pattern: broad
- effect: scripts/e2e/dc-render.js 의 VIEW_ALIASES 에 별칭 후보를 더하면 된다.

## 3. AppBar 를 캔버스(두 줄)로 바꾸면서 이전 버튼을 어떻게 하나
- options: (a) 지운다 (b) 캔버스에 없는 이전 판 버튼(mainMenuButton · paletteButton · themeToggle · ws_diagnostics)은 숨겨서 남긴다
- chosen: (b)
- why: 기존 시험(tests/ui/shell_test.cpp)이 이 객체들을 찾아 누르고, 공개 API 는 더하기만 해야 한다(병렬 카드). 화면에는 캔버스대로
  메뉴 막대 · 테마 세그먼트(다크 | 라이트) · 범위 토글 "이 PC ⇄" · 작업 공간 4개만 보인다. 진단은 '보기' 메뉴의 workspace.diagnostics,
  명령 검색은 Ctrl+K · '보기' 메뉴로 간다. pattern: follow-recommended
- effect: 다음 정리 때 시험을 새 객체(themeDark · themeLight · scopeToggle · menuBar_*)로 옮기면 숨긴 버튼을 지울 수 있다.

## 4. 아랫줄 메뉴 막대의 항목을 어디서 가져오나
- options: (a) 조립(app_controller.cpp — c1 범위 밖)을 고쳐 메뉴별로 채우게 한다 (b) AppBar 가 mainMenu() 를 거울처럼 보인다 —
  같은 이름의 하위 메뉴 + 하위 메뉴 밖 항목은 규칙(app.quit → 파일, window.* → 창, 나머지 → 보기)
- chosen: (b)
- why: 조립 파일은 이 카드가 고칠 수 없고, ScreenHost::menuNames() 가 이미 캔버스의 9개 메뉴 이름과 같다. 메뉴를 열 때마다 다시 모으므로
  나중에 화면이 더한 항목도 보인다. pattern: reuse
- effect: src/ui/app_bar.cpp 의 looseMenuOf(). 조립이 항목을 하위 메뉴에 직접 넣으면 규칙은 쓰이지 않는다.

## 5. 사용자 "admin ▾" · 위치(crumb) — 값이 어디서 오나 (범위 밖 변경 요청)
- options: (a) AppBar 가 세션을 직접 알게 한다(net 의존) (b) AppBar::setUser · setCrumb 를 더하고 조립이 부른다
- chosen: (b) — 값이 없으면 숨는다
- why: ui 부품은 net 을 모른다(계층). 조립(apps/nvr-client/src/app/app_controller.cpp)은 이 카드의 경로가 아니다.
- effect: **조립 쪽 변경이 필요하다**: 로그인 뒤 `window_->appBar()->setUser(<사용자 ID>)` 와 `setCrumb(<서버/관제센터 이름>)`,
  사용자 메뉴(`appBar()->userMenu()`)에 '로그아웃 · 비밀번호 변경 · 화면 잠금' 동작을 넣는다. 그 전까지 이 두 자리는 비어 있다(common.md '남김').

## 6. `?` 팝업의 '자세히' — 캔버스(늘 펼침) vs 설계 문서([자세히] 버튼)
- options: (a) 캔버스처럼 늘 펼침 (b) 설계 문서 · 기존 시험대로 [자세히] 로 펼침
- chosen: (b) + 캔버스의 구분선(ln) · 12px tx3 모양
- why: 설계 문서 C-Help 가 "[자세히](규칙 · 단축키 · 예외)" 이고 기존 시험이 접힘 → 펼침을 확인한다. 나머지(너비 300 · 안쪽 12 · 제목 13/600 ·
  닫기 20/x16 · 본문 12.5/1.6 · 열림 acb/ac/act · 포커스 이동 · 가장자리에서 왼쪽 · 위)는 캔버스 · 디자인 시스템대로 맞췄다.
- effect: src/ui/help_button.cpp. 늘 펼치려면 detail->hide() 와 helpMore 를 빼면 된다(시험도 함께).

## 7. 상태 표시줄 항목 위치 — 캔버스(왼쪽부터 항목, 오른쪽 끝 [시스템 상태] · 시각) vs Qt QStatusBar
- options: (a) 항목을 왼쪽 일반 위젯으로(알림 showMessage 가 뜨면 Qt 가 일반 위젯을 숨긴다) (b) 항목은 오른쪽 영구 위젯, 왼쪽은 알림 글
- chosen: (b) — 끝 묶음(? · [시스템 상태] · 현재 시각)은 늘 맨 끝, addStatusWidget 은 그 앞에 넣는다
- why: 알림(showNotice — 여러 화면이 씀)이 뜨는 동안 연결 · 노드 같은 상태가 사라지면 안 된다. 기존 시험이 currentMessage 를 본다.
- effect: 항목 묶음이 오른쪽에 붙는다(common.md '남김'). 알림을 토스트로 옮기면 왼쪽 정렬로 바꿀 수 있다.

## 8. 타일 I-ONLY · MAIN 표시 자리 — 캔버스(아래 스트림 칩) vs 기존 시험(상단 배지)
- options: (a) 캔버스처럼 아래 칩으로 옮김(기존 시험이 깨짐) (b) 상단 배지 유지 + 아래 칩에도 단계(SUB/MAIN) · 해상도 · fps
- chosen: (b)
- why: tests/gridview 가 badgeText 에 I-ONLY · MAIN 이 있음을 고정한다(시험은 고치지 않는다). 아래 칩은 캔버스처럼 OSD 시각(왼쪽) ·
  스트림(오른쪽) 둘로 나눴다.
- effect: src/gridview/tile_widget.cpp badges(). 시험을 옮기면 상단 배지에서 뺄 수 있다.

## 9. 재생 레인 '녹화 공백' 색 — hatch1/hatch2(회색 토큰) vs 캔버스(rec 빗금 + rec 테두리)
- options: (a) 토큰 표 설명대로 회색 빗금 유지 (b) 캔버스 Playback · 디자인 시스템 3절(녹화 공백 = rec 면 · rect 글자 · warning 아이콘)
- chosen: (b) — hatch1 바탕 위 rec 빗금 · rec 1px 테두리 · 자리가 되면 ⚠ + "장애 공백"(rect)
- why: 3절 '의미 색 · 모양 짝' 이 녹화 공백을 빨강 + ⚠ 로 정하고, 캔버스도 그렇게 그린다. 회색이면 "스케줄 외" 와 구분되지 않는다.
- effect: src/timeline/timeline_widget.cpp paintHatch().

## 10. 코드성 값 글꼴(OSD 시각 · 시각 · 고정폭 값) — IBM Plex Mono 번들 vs 시스템 대체
- options: (a) Plex Mono OTF 를 res 에 번들 (b) 대체 순서(IBM Plex Mono → Consolas → 맑은 고딕)만 두고 설치돼 있으면 쓴다
- chosen: (b) — ui::monoFont()
- why: 본문 글꼴도 Pretendard 번들 대신 시스템 글꼴로 정한 기존 결정(theme.cpp uiFont 주석)과 같은 방향. 번들은 라이선스 · 크기 · 렌더
  비교(K5 완료 기준)가 따로 필요하다.
- effect: 번들하려면 res/fonts 에 OTF 를 넣고 QFontDatabase::addApplicationFont 한 줄.

## 11. e2e 프리셋 생성기(VS 2022 고정) — 프리셋 고침(범위 밖) vs e2e.ps1 에서 덮어쓰기
- options: (a) CMakePresets.json 을 고친다(이 카드 경로 밖) (b) e2e.ps1 이 check.ps1 과 같은 규칙으로 생성기를 골라 `--preset e2e -G <생성기>`
- chosen: (b) — 캐시의 생성기가 다르면 `--fresh`
- why: VS 2026 만 있는 이 PC 에서 프리셋 구성이 MSB8020(v143 없음)으로 실패했다. check.ps1 은 이미 같은 규칙으로 돈다. pattern: reuse
- effect: scripts/e2e.ps1 Find-Generator. 환경 변수 NVR_CMAKE_GENERATOR 로 고정할 수 있다.

## 12. 버튼 '작게' 를 무엇으로 표시하나 — 동적 속성 이름
- options: (a) size="small" (b) buttonSize="small"
- chosen: (b)
- why: "size" 는 QWidget 의 기존 Q_PROPERTY(QSize)라 문자열을 넣으면 무시된다(시험으로 확인).
- effect: QSS `QPushButton[buttonSize="small"]` · kit::setButtonSmall().
