# PLAN — 주 창 메뉴 막대 9개 채우기 (t-20261026-100133-929c)

## 목표
AppBar 아랫줄 메뉴 "파일 · 보기 · 카메라 · 재생 · 이벤트 · 도구 · 관리 · 창 · 도움말" 을 모두 채운다.
- 버튼 글자 "파일(&F)" 처럼 Alt 니모닉(F V C P E T A W H). objectName 은 `menuBar_<이름>` 그대로, 폭은 '&' 를 빼고 잰다.
- 펼친 한 줄 = [아이콘 16px] [이름] …… [단축키(오른쪽)] — QMenu 기본 그리기. 단축키 = ActionRegistry 의 지금 키(사용자 키 · S15 변경 즉시, 떼어진 키도).
- 아이콘 = Phosphor Regular(MIT, @phosphor-icons/core 2.1.1) — res/icons 에 더함(qrc 는 CMake glob 이 자동 등록).
- 묶음별 구분선, 이미 있는 동작 id 만 쓴다.

## 진행
- [x] 구성표 `apps/nvr-client/src/app/menu_catalog.{h,cpp}` — 메뉴 → 묶음 → {id, 아이콘}, 하위 메뉴(보기›그리드 · 보기›탭 · 카메라›PTZ), 화면 모듈 자리 `kScreenItems`, `menuIcon(id)`(표 + settings.page.* · window.tool.* 아이콘)
- [x] `AppController::buildMenu` — 하위 메뉴 9개(`menu_<이름>`)는 한 번 만들고 다시 만들 때는 비우고 채움(알람 창 AppBar 가 mainMenu() 항목을 복사해 두므로 객체 유지). 없는 id 는 건너뜀, 빈 묶음 · 빈 하위 메뉴 · 남는 구분선 없음. 파일›종료(app.quit) · 도움말›정보(help.about, QMessageBox::about + nvr_buildinfo 버전)는 조립이 가진 QAction.
- [x] `ScreenHost::addSettingsPage` 가 `settings.page.<id>`("<페이지 이름>…")를 등록 · "관리" 에 설정 묶음(group)별로 넣음. `addMenuAction(menu, id, group)` · `menuGroup(id)` 추가.
- [x] `ActionRegistry::applyState` 가 QAction 동적 속성 `registryKey`(`actions::kMenuKeyProperty`)에 지금 키를 남김.
- [x] `AppBar` — 니모닉 버튼 글자, `fitTextWidth` 가 '&' 를 빼고 잼, `fillMenu` 가 같은 이름 하위 메뉴를 대리 항목으로 옮김(`mirrorMenu`), `looseMenuOf`(하위 메뉴 밖 항목 규칙) 삭제.
- [x] 알람 콘솔 · E-map · 시스템 상태를 `host->addToolWindow` 로 — "창" 메뉴에 나옴.
- [x] "메뉴 넣지 않는다" 주석들(audit · discovery · event_search · rules · playback · shortcuts · live_screen DECISIONS 14) 갱신.
- [x] 아이콘 68개 추가(res/icons), NOTICE 의 Phosphor 항목에 메뉴 막대 · 2.1.1 표기.
- [x] 시험: tests/app `ScreensInstalledAfterLoginBuildMenu`(다시 씀) · `MenuBarShowsRegistryKeysAndIcons`(새), tests/ui fidelity `AppBarTwoRowsLikeCanvas`(니모닉 · 폭) · `MenuBarMirrorsMainMenu`(다시 씀), tests/screens_health(창 메뉴 = window.tool.health).
- [x] 헤디드: `scripts/e2e/overlay.ps1`(안내 창), `scripts/e2e.ps1` 단계 필드 `overlay`, 시나리오 `apps/nvr-client/e2e/scenarios/s0-menubar.json`.
- [x] 빌드 · 관련 시험 · check.ps1
- [x] 헤디드 실행 → `docs/designs/fidelity/menubar-2026-10-26.md` + `docs/designs/fidelity/img/menubar/*.png`
- [x] 헤디드에서 찾은 것 고침: 버튼 글자 줄어 그림("파…)") → fitTextWidth 가 '&' 까지 잼(결정 7) · 체크 항목 아이콘이 체크 표시를 가림 → 아이콘 뺌(결정 8)

## 결정
`.harness/t-20261026-100133-929c/DECISIONS.md` (1 대리 항목 · 2 구성표 · 3 관리 = addSettingsPage · 4 이전 "메뉴 안 넣음" 결정 바꿈 · 5 정보/종료 · 6 스크린샷 방식)

## 새로 온 사람을 위한 위치
- 메뉴 차례 · 아이콘: `apps/nvr-client/src/app/menu_catalog.cpp`
- 조립: `apps/nvr-client/src/app/app_controller.cpp` `buildMenu()`
- 펼침 그리기: `apps/nvr-client/src/ui/app_bar.cpp` `mirrorMenu()` · `AppBar::fillMenu()`
- 화면 모듈 메뉴 API: `apps/nvr-client/src/screens/screen_host.{h,cpp}`
- 빌드: VS 2026 이 깔린 PC 라 `scripts/check.ps1` 의 생성기 판단(2022 없으면 2026)과 같은 `build/check`.

## 검증(명령 · 결과)
- 빌드: `cmake -S . -B build/check -G "Visual Studio 18 2026" -A x64 -DNVR_DEPS=…` · `cmake --build build/check --config Release` → 성공(오류 0).
- client 시험 실행 파일 전부(QT_QPA_PLATFORM=offscreen, 포트 슬롯 잡고 차례로): app 5/5 · screens_host · screens_health · screens_alarm(알람 창 AppBar 거울 단언 포함) · actions 등 통과.
  - `nvr_client_ui_test` 를 한 프로세스로 돌리면 `ThemeTest.FocusRingOnlyForKeyboardFocus` 가 `FidelityTest.F6CyclesRegions` 뒤에서 실패 — **원래 app_bar.cpp 로 되돌려 빌드해도 같다(기존 순서 의존)**. ctest 는 시험마다 따로 돌려 통과.
  - `RegionGroupTest.FailBandWrapsInNarrowWindow` 는 묶어 돌릴 때 한 번 실패, 단독 통과(부하 흔들림, 메뉴와 무관).
- `scripts/check.ps1` 1회차: 1754 중 1753 통과, `DownloadPageTest.ConnectionDropWaitsThenResumeNow` 1건 실패(시간 대기 시험) → 단독 `--gtest_repeat=5` 5/5 통과. **2회차: 종료 코드 0 · 1754/1754 통과.**
- 헤디드: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Scenario "apps/nvr-client/e2e/scenarios/s0-menubar.json"` → `s0-menubar 통과 53/53`(두 번 — 고치기 전 · 뒤). 안내 창(overlay) 표시, 서버 · 카메라는 끝에 정리됨.

## 남은 일
- 없음(목표 범위). 참고: 메뉴로 도구 창을 열면 의도(system.health · alarm.console)가 하는 창 크기 키우기는 거치지 않는다(결정 4).
