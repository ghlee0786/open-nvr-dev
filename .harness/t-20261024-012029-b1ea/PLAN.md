# PLAN — c2 테마 토큰 · 메인 창 셸 · AppBar · HelpButton (factory f-20261024-002920-8040)

## 목표
apps/nvr-client/src/ui 에 계약 4(ThemeManager)와 계약 5(MainWindow · AppBar · HelpButton)를 구현하고
tests/ui 에 오프스크린 시험을 둔다. 화면 세부(S0–S23)는 만들지 않는다. 쓰기 범위: `apps/nvr-client/src/ui/**`, `apps/nvr-client/tests/ui/**`.

계약 전문 · 토큰 표는 이 작업 프롬프트에서 잘려 있었다 — 계획 세션 기록
`C:\Users\lsiri\.claude\projects\D--workspace-cpp-nvr--harness-worktrees-f-20261024-002920-8040-plan\*.jsonl` 의 "contracts" 필드(계약 4·5)와
요청 원문의 "테마 토큰(다크 / 라이트)" 표에서 읽었다. 토큰 값은 src/ui/theme.cpp 의 `kTokens` 와 tests/ui/theme_test.cpp 의 `kExpected` 에 그대로 있다.

## 진행
- [x] src/ui/theme.h/.cpp — `Theme` · 순수 함수 `themeId` · `themeTokenNames` · `themeColor` · `themePalette` · `applyThemeTokens`(@토큰 → #RRGGBB, 가장 긴 이름으로 맞춤) · `themeStyleSheet`(내장 QSS 템플릿) · `ThemeManager`(instance · theme · setTheme · toggle · restore · color · themeChanged). Fusion 스타일, `QApplication::setPalette` + `qApp->setStyleSheet`, client.ini `ui/theme`=dark|light.
- [x] src/ui/app_bar.h/.cpp — 메뉴 버튼(mainMenu) · 제목 · 작업 공간 세그먼트 5개(workspaceRequested) · 명령 검색 버튼(paletteRequested) · 배지 CPU/GPU/RAM/디스크/NET(`badgeText` · `badgeColorToken`) · 배지 클릭 → 상세 팝업(Qt::Popup, items 표) · 이 PC/서버 범위 세그먼트(범위별 마지막 스냅샷 기억, resourceScopeChanged) · 테마 전환 버튼.
- [x] src/ui/help_button.h/.cpp — ? 버튼 → 제목 · 안내 · [자세히]/[접기] 팝업(Qt::Popup, Esc/바깥 클릭으로 닫힘).
- [x] src/ui/main_window.h/.cpp — setMenuWidget(AppBar) · dockLeft("카메라") · dockRight("이벤트") · 중앙 QStackedWidget(workspaceStack, 작업 공간마다 '… — 준비 중' 자리 표시) · showNotice · addStatusWidget · AppBar 요청 → setWorkspace.
- [x] tests/ui/theme_test.cpp(6) · tests/ui/shell_test.cpp(6) — 실행 파일 nvr_client_ui_test.
- [x] 전체 check.ps1 (결과는 아래 "검증")

## 알아 둘 것(다른 카드 · 다음 사람)
- 위젯 objectName(시험 · QSS 가 쓴다): AppBar `appBar` · `appTitle` · `mainMenuButton` · `mainMenu` · `ws_<workspaceId>` · `paletteButton` · `badgeCpu|Gpu|Ram|Disk|Net` · `scopeThisPc|scopeServer` · `themeToggle` · 팝업 `resourcePopup`(`popupTitle` · `popupDetail` · `popupTable`). HelpButton `helpButton` · 팝업 `helpPopup`(`helpTitle` · `helpBody` · `helpMore` · `helpDetail`). MainWindow `dockLeft` · `dockRight` · `workspaceStack` · `placeholder_<workspaceId>`.
- 앱 QSS 가 걸리면 `qApp->style()` 은 QStyleSheetStyle 감싸개라 `name()` 이 비어 있다(시험은 QSS 를 잠시 떼고 Fusion 을 확인).
- ThemeManager 는 싱글턴이라 처음 instance() 때의 NVR_CLIENT_DATA_DIR 에서 복원한다 — 시험은 SetUp 에서 `tempDataDir()` 를 먼저 부른다.
- 영상 위 오버레이 등은 `color("vid")`(두 테마 모두 #080A0D) 기준으로 칠한다.
- VS 생성기에서 tests/ui 에 파일을 새로 더하면 `cmake -S . -B build/check` 로 다시 구성해야 대상이 생긴다(특정 대상만 빌드하면 ZERO_CHECK 가 새 대상을 못 만든다).

## 검증(이 세션에서 돌린 것)
- `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:/workspace_cpp/nvr-deps` → 구성 성공.
- `cmake --build build/check --config Release --parallel --target nvr_client_ui_test` → 경고 0 · 오류 0.
- `build/check/bin/Release/nvr_client_ui_test.exe`(PATH 에 Qt · ffmpeg bin, QT_QPA_PLATFORM=offscreen) → 12/12 통과. `--gtest_shuffle` 5회 모두 12/12. 표준 오류에 QSS 파싱 경고 없음.
- 임시 시험으로 다크/라이트 MainWindow 를 오프스크린 캡처해 색 적용(배경 · 도크 제목 · 상태 표시줄 · 선택 세그먼트 acb/ac · 배지 ev/rec)을 눈으로 확인한 뒤 그 시험 파일은 지웠다.
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, 빌드 경고(`warning C`) 0, "100% tests passed, 0 tests failed out of 319"(ShellTest · ThemeTest · ThemeTokens 12개 포함; ProcessHelper.Sleep · SpawnAndSleep 2개는 원래 Disabled).

## 남은 일
없음(이 카드 범위). 메뉴 항목 · 작업 공간 화면 · 도크 내용 · 리소스 표본 연결은 c3 · c8 · c10 · c11.
