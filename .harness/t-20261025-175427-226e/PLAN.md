# PLAN — c6 S15 단축키 · 명령 팔레트

## 목표
설계 문서 S15(docs/designs/2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md 314행~) 와 wireframes/Shortcuts.dc.html · Help.dc.html 대로:
1. 설정 페이지 `shortcuts`(루트 objectName `S15`): 범위별 동작 목록 · 검색 · 키 바꾸기(충돌 표시 · 덮어쓰기 확인) · 기본값으로(행 · 편집 줄) · 전체 되돌리기(2차 확인) · 단축키 도움말 덮개.
2. 명령 팔레트(src/actions/command_palette.*): 퍼지 검색 · 최근 사용 · 카메라 · 화면 · 동작 결과 · 비활성 항목은 이유 툴팁과 함께 보이되 실행 안 됨. 의도 `palette.open {query?}` 등록 · app.palette(Ctrl+K) 연결.
3. 시험 tests/actions · tests/screens_shortcuts(offscreen), E2E e2e/scenarios/s15-*.json.

## 기반(추가 지시)
ActionRegistry · 단축키 덮어쓰기 · 충돌 검사 · Ctrl+K 명령 팔레트의 기반은 main 의 407d171(factory f-20261024-002920-8040 c8)이다. 이 카드는 그것을 새로 만들지 않고 위에 얹었다. 407d171 은 HEAD 의 조상이고 `src/actions` · `tests/actions` 의 차이는 더하기 위주(+219/−11, 지운 것은 주석 · 여백 상수뿐)다 — DECISIONS 12.

## 바꿀 수 있는 경로
`apps/nvr-client/src/screens/shortcuts/**`, `src/actions/**`, `tests/actions/**`, `tests/screens_shortcuts/**`, `e2e/scenarios/s15-*.json`, 이 폴더.

## 새로 온 사람을 위한 지도
- 동작 레지스트리: `src/actions/action_registry.{h,cpp}` — 동작마다 QAction(objectName=id). 충돌 = 같은 범위 또는 한쪽이 전역. `setUserKey`(충돌이면 false + 상대 id), `resetUserKey`, `applyUserOverrides`(전체 교체), `conflicts()`, `groupedByScope()`.
  - 이번에 더함: `forceUserKey(id,key)`(충돌 상대 키를 비우고 한 번에 적용, keysChanged 1회, 비운 id 목록 반환) · `isCustomized(id)` · `def(id)`.
- 팔레트: `src/actions/command_palette.{h,cpp}` — 조립(src/app/app_controller.cpp 97행)이 주 창 자식으로 만들고 카메라 · 탭 출처를 준다. 만들 때 app.palette triggered → popup 연결(이미 있던 것).
  - 이번에 더함: `Kind::Screen` · `setScreenSource` · `screenChosen` · `popupWithQuery` · `PaletteItem::disabled_reason`(동작이면 "지금 화면에서는 쓸 수 없음 — <범위> 범위 동작") · 행 툴팁 · 안내 줄 `paletteHint`(비활성 고름) · 결과 없음 `paletteEmpty`("이름 · IP · 시각으로 찾아 보세요" + 예시) · 여백은 ui/metrics.
- S15 모듈 `src/screens/shortcuts/`:
  - `install.cpp` — 설정 페이지 등록("shortcuts", 제목 "단축키", 묶음 "도구"), 의도 `palette.open`, help.shortcuts(F1) → 도움말 덮개 toggle, 팔레트 화면 출처(`kScreens` 표) · screenChosen → settings.open / 의도.
  - `shortcuts_page.{h,cpp}` — `ShortcutsPage`(S15). 요소 objectName: `S15-02`(표, QTreeWidget, 범위 묶음 행 + 동작 행) · `S15-02-key-<id>`(키 칸 버튼, 동적 속성 `keycap` = normal|changed|editing|conflict) · `S15-02-reset-<id>`(행 기본값, 바꾼 행만) · `S15-02-search` · `S15-02-scope-{all,global,grid,live,playback,ptz,alarm}` · `S15-02-count` · `S15-02-save`(LayoutSync dirty) · `S15-02-empty` · 편집 줄 `S15-02-edit` / `-editTitle` / `-capture`(키 받는 칸) / `-conflict` / `-overwrite` / `-clear` / `-default` / `-close` · 충돌 띠 `S15-03`(속성 conflict) / `S15-03-summary` / `S15-03-fix-<n>` · 전체 되돌리기 `S15-03-reset` → 확인 띠 `S15-03-resetAsk` / `-resetCancel` / `-resetConfirm` · `S15-help`(도움말 덮개 버튼).
  - 키 받는 칸(KeyCapture, shortcuts_page.cpp 안)은 ShortcutOverride 를 수락해 Ctrl+K 같은 전역 단축키보다 먼저 키를 받는다. Tab/Shift+Tab 도 키로 받는다. Esc 단독 = 취소.
  - 표 안 버튼의 clicked 는 QueuedConnection(처리 중 rebuild 가 그 버튼을 지운다), rebuild 는 옛 칸 버튼을 바로 지운다(deleteLater 로 남으면 같은 objectName 찾기가 헷갈린다).
  - `shortcut_help.{h,cpp}` — `ShortcutHelp`(objectName `shortcutHelp`) 주 창 덮개. 범위별 3단, 꺼진 범위는 "· 지금 쓸 수 없음", 키 없는 동작은 뺀다. Esc · [닫기] · 카드 밖 클릭으로 닫음, [단축키 바꾸기…](`shortcutHelpEdit`) → settings.open shortcuts.
- 저장: 레지스트리 keysChanged → AppController 가 model.setShortcuts → LayoutSync 가 서버로(이 카드 밖, 이미 있음).

## 진행
- [x] 조사: 설계 S15 · 와이어프레임 · 기존 레지스트리/팔레트/조립/ScreenHost · roles 화면 관례 · tests/app 메뉴 고정 시험
- [x] ActionRegistry: forceUserKey · isCustomized · def (+ 시험 2개)
- [x] CommandPalette: 화면 결과 · 비활성 이유 툴팁/안내 · 결과 없음 · popupWithQuery (+ 시험 3개)
- [x] S15 페이지 · 도움말 덮개 · install (+ tests/screens_shortcuts 9개)
- [x] E2E 시나리오 s15-palette.json · s15-rebind.json
- [x] 빌드 · 시험 통과 확인 (아래 '검증' 에 기록)
- [x] scripts/check.ps1 (991개 중 무관한 흔들림 2개 — 아래)
- [x] 오프스크린 스크린샷으로 배치 점검(키 칸 겹침 · 도움말 가로 넘침 고침)
- [ ] 헤디드 E2E s15-*.json 실행 — 이 세션에서는 돌리지 않았다(아래 '남은 일')

## 결정
DECISIONS.md 참고(12건, 12 = 추가 지시: 407d171 기반 위에 얹기). 요약: palette.open 은 주 창 자식 팔레트를 findChild · popupWithQuery 별도 이름 · 화면 결과 Kind::Screen · 비활성은 닫지 않고 이유 · 충돌 규칙 기존 유지 · 덮어쓰기 = 충돌 문장 + [덮어쓰기] · 전체 되돌리기 = 확인 띠 · 도움말 덮개 = F1 + 버튼 · 메뉴 안 넣음(tests/app 고정) · 바로 적용 · S15-04 입력 장치 범위 밖.

## 검증
빌드 폴더 build/check(Release, scripts/check.ps1 과 같은 구성). Qt/FFmpeg DLL 은 C:\workspace_cpp
vr-deps 에서 PATH 에 넣고 QT_QPA_PLATFORM=offscreen.
- `cmake --build build/check --config Release --target nvr_client_actions_test nvr_client_screens_shortcuts_test nvr_client_app_test` → 성공
- `build/check/bin/Release/nvr_client_actions_test.exe` → `[  PASSED  ] 22 tests.` (registry ForceUserKeyClearsConflicts · DefAndIsCustomized, palette DisabledItemShowsReasonAndDoesNotRun · ScreenItemsChosenAndDisabledReason · NoResultsHintAndQueryOpen 포함)
- `build/check/bin/Release/nvr_client_screens_shortcuts_test.exe` → `[  PASSED  ] 9 tests.`
- `build/check/bin/Release/nvr_client_app_test.exe` → `[  PASSED  ] 3 tests.` (메뉴 고정 시험은 ctest 의 AppTest.* 로 아래에서 통과)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 빌드 성공, ctest `99% tests passed, 2 tests failed out of 991`:
  `RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus`(S11 화면) · `RtspClientUdp.StreamsOverUdp`(서버 RTSP) — 둘 다 이 카드가 건드리지 않는 코드.
  다시: `ctest --test-dir build/check -C Release -R "RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus|RtspClientUdp.StreamsOverUdp|Shortcut|Palette|Defaults\.|AppTest" --repeat until-fail:3` → `100% tests passed, 0 tests failed out of 40` (부하 때만 흔들림).
- 그 뒤 shortcuts 모듈의 배치만 고쳤다(행 높이 · 도움말 줄바꿈) — 위 세 시험 실행 파일을 다시 돌려 통과.
- E2E 시나리오 JSON 은 `python -c "json.load(...)"` 로 문법만 확인.

## 남은 일 · 알려진 한계
- 헤디드 E2E(`scripts/e2e.ps1 -Scenario "apps/nvr-client/e2e/scenarios/s15-*.json"`)는 이 세션에서 돌리지 않았다 — 실제 마우스 · 화면을 쓰고 e2e 프리셋 전체 빌드가 필요하며, 같은 PC 에서 다른 작업자가 동시에 돌아 서로 입력을 방해할 수 있다. objectName · 동작 흐름은 offscreen 시험이 같은 경로로 확인한다. 비교 이미지(`data/e2e/compare/s15-*-S15.png`)도 그때 만든다.
- E2E(헤디드)는 scripts/e2e.ps1 로 돌린다 — 실제 창 · 마우스를 써서 check.ps1 에는 들어가지 않는다.
- s15-rebind 가 중간에 실패하면 데모 서버의 admin 사용자 화면 구성에 바꾼 키가 남을 수 있다 — 시나리오 끝에서 전체 기본값으로 되돌린다. 남았으면 S15 에서 [기본값으로] 를 누른다.
- S15-04 입력 장치 · Esc 단계별 처리 · 범위 위계 충돌 규칙은 이번 범위 밖(DECISIONS 5 · 11).
