# PLAN — c1 화면 기반(ScreenHost · ScreenContext · ui/kit · 설정 작업 공간 · 모듈 설치 자리)

## 목표
화면 카드들이 서로 · AppController 를 건드리지 않고 화면을 끼울 수 있는 기반. 화면 자체는 만들지 않는다.

## 진행
- [x] `src/screens/screen_context.h` — ScreenContext(session · rest · model · sync · actions · window · windows · live · host)
- [x] `src/screens/screen_host.{h,cpp}` — setWorkspacePage · addLeftDock/addRightDock · addBottomPanel · addSettingsPage · addToolWindow · addMenuAction(+menuNames · menuActions · menuChanged) · registerIntent · hasIntent · invoke(모르면 "준비 중") · overlayParent. 'settings.open {page}' 를 생성자에서 등록.
- [x] `src/screens/installers.h` + 18개 모듈의 빈 `install.cpp`(login camera_tree live playback grid_editor multimonitor export event_search health discovery camera_settings region_group roles storage_cluster shortcuts alarm emap audit). `installAll` 이 모두 부른다.
- [x] `src/screens/live/live_page.{h,cpp}` — AppController 에 있던 라이브 페이지(탭 바 + 활성 탭 GridView + 안내)를 그대로 옮김. objectName `livePage` · `liveTabs` 유지.
- [x] AppController — 생성자에서 ScreenHost · LivePage, 처음 loggedIn 뒤 `installScreens()`(ScreenContext → installAll → 새 동작을 창에 붙임 → buildMenu). buildMenu 는 기존 항목 → `menu_<이름>` 하위 메뉴(ScreenHost 항목) → 종료, menuChanged 에 다시 만든다. 공개 `screenHost()` · `screensInstalled()`.
- [x] MainWindow — `centralSplit`(작업 공간 스택 + `bottomPanel`), addDock, setBottomPanel, 설정 작업 공간(`settingsWorkspace` = `settingsNav` 묶음별 목록 + `settingsStack`, 처음 열 때 factory), openSettingsPage · settingsPage · settingsPageIds · settingsPageOpened, 별도 창 addToolWindow · openToolWindow · toolWindow. 작업 공간 enum 은 이미 라이브 · 재생 · 이벤트 검색 · 설정 · 진단이라 그대로.
- [x] `src/ui/kit/` — style(setThemedStyle · repolish) · buttons(primary · secondary · ghost · iconButton · tooltipWithKey) · screen_state · feature_probe(classifyProbe · featureProbe · applyProbe) · toast · danger_confirm · form_row · toolbar(Toolbar · SectionHeader) · data_table · badge · format_time · require_permission
- [x] 시험: `tests/screens_host/screens_host_test.cpp`(5) · `tests/kit/kit_test.cpp`(8) · `tests/app/app_test.cpp` 에 ScreensInstalledAfterLoginBuildMenu 추가
- [x] `scripts/check.ps1` 전체 — 종료 코드 0

## 결정
DECISIONS.md 1–9 참조(라이브 페이지 생성 시점 · 하단 패널 모양 · 도크 · 별도 창 동작 id · 메뉴 쌓기 · 설정 첫 페이지 · 아이콘 · kit QSS · export 네임스페이스).

## 발견 · 주의
- 쓸 수 있는 경로에 `res/icons` · `ui/theme.cpp` · `ui/app_bar.*` 가 없다 → 새 아이콘 · 앱 QSS · 가로 메뉴 줄은 다른 카드 몫(DECISIONS 5 · 7 · 8).
- 계약 원문은 'settings.open {page} — c1(페이지 id: camera privacy region_group roles storage cluster event_rules disc…' 에서 잘려 있었다. 페이지 id 는 등록하는 카드가 정하므로 기반은 목록을 고정하지 않는다.
- 같은 이름의 `install.cpp` 가 여러 폴더에 있어도 CMake(VS 생성기)가 오브젝트 경로를 나눠 준다 — 빌드 확인함.
- 꺼진(보이지 않은) 최상위 위젯은 `isHidden()` 이 true 다 — 시험에서 '숨기지 않음' 은 부모 안에서 확인.

## 새로 온 사람이 볼 곳
- 화면 카드: `src/screens/<모듈>/install.cpp` 의 `installX(const ScreenContext& ctx)` 에서 `ctx.host->…` 로 등록. 공용 부품은 `src/ui/kit/*.h`.
- 조립: `src/app/app_controller.cpp`(installScreens · buildMenu · refreshLive).
- 셸: `src/ui/main_window.cpp`.

## 검증(이 세션에서 돌린 것)
- `cmake --build build/check --config Release --target nvr_client_kit_test nvr_client_screens_host_test nvr_client_app_test nvr_client_ui_test` → 오류 없음
- `nvr_client_kit_test` 7/8 → requirePermission 시험의 isHidden 단언 고침(부모 패널) 뒤 다시 돌림(아래)
- `nvr_client_screens_host_test` 5/5 · `nvr_client_ui_test` 18/18 · `nvr_client_app_test` 3/3 통과
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, "100% tests passed, 0 tests failed out of 642"(비활성 4개는 원래 Not Run). 새 시험 nvr_client_kit_test 8개 · nvr_client_screens_host_test 5개 포함

## 남은 일
- 화면 카드들(c2–c22)이 각 install.cpp 를 채운다.
