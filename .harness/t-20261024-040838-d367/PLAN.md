# PLAN — c8 ActionRegistry · 단축키 덮어쓰기 · 충돌 검사 · Ctrl+K 명령 팔레트 (factory f-20261024-002920-8040)

## 목표
`apps/nvr-client/src/actions/` 에 계약 11(PRD R10)을 구현하고 `apps/nvr-client/tests/actions/` 에 시험을 둔다.
쓰기 범위: `apps/nvr-client/src/actions/**`, `apps/nvr-client/tests/actions/**`.

계약 전문은 작업 프롬프트에서 잘려 있었다 — `D:/workspace_cpp/nvr/.git/harness/factory/f-20261024-002920-8040/run.json` 의
`plan.contracts` 필드 "## 11. 동작(c8)" 에서 읽었다(동작 id · 기본 키 · 범위 표 포함). PRD R10 은
`git show main:docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md` 의 "### R10. 단축키 체계".

## 진행
- [x] `actions/action_registry.h/.cpp` — `Scope` · `scopeName` · `ActionDef` · `ActionRegistry`(add · action · all · key · setUserKey · resetUserKey ·
  userOverrides · applyUserOverrides · conflicts · setActiveScopes · activeScopes · groupedByScope · signal keysChanged) · `registerDefaults`(86개).
- [x] `actions/command_palette.h/.cpp` — `PaletteItem`(+ enabled · boost) · `search()` · `CommandPalette`(Qt::Popup, 입력 줄 + QTreeWidget 4열).
- [x] 시험 `tests/actions/` 2파일 17개(실행 파일 `nvr_client_actions_test`).
- [x] 전체 check.ps1 (결과는 아래 "검증")

## 설계 요약
- QAction: objectName=id, text=이름, Global → `Qt::ApplicationShortcut`, 그 밖 → `Qt::WindowShortcut`. 레지스트리가 parent(QObject)이며
  위젯에 붙이지 않는다 — **c11 이 메인 창(과 분리 창)에 `addAction` 해야 단축키가 눌린다.**
- 충돌 = 같은 키 && (같은 범위 || 한쪽 Global). setUserKey 는 충돌이면 false + 상대 id, 빈 키 = 키 없음, 기본 키와 같으면 덮어쓰기 삭제.
- applyUserOverrides 는 덮어쓰기를 통째로 바꾼다(모르는 id · 잘못된 키 · 충돌은 무시하고 그 id 목록 반환). 키 문자열은 PortableText.
- setActiveScopes: Global 은 늘 켜짐. 범위 밖 → setEnabled(false). 켜진 비전역 범위끼리 같은 키면 Scope 순서가 뒤인 범위가 키를 갖고 앞쪽은 QAction 단축키를 뗀다.
- 팔레트: 동작(app.palette 제외) · setCameraSource · setTabSource 를 popup 때 모아 한 목록. 입력마다 search(대소문자 무시, 부분 문자열 > 단어 시작 > 퍼지 > 부제, 한글 초성),
  비활성 동작은 뒤로, 최근 실행(메모리 9개)은 가산. 빈 입력은 최근 → 자주 쓰는 동작. 위/아래 · Enter · Esc 는 입력 줄 이벤트 필터. 색은 앱 QPalette/QSS.
- 시험에서 위젯 objectName: `commandPalette` · `paletteFrame` · `paletteInput` · `paletteList`(열 0 종류 · 1 제목 · 2 부제 · 3 키 힌트).

## 알아 둘 것(다른 카드 · 다음 사람)
- c11(조립): `ActionRegistry reg; registerDefaults(reg); reg.applyUserOverrides(model.layout().shortcuts)`(무시 목록은 알림),
  keysChanged → `model->setShortcuts(reg.userOverrides())`. 창에 `for (def : reg.all()) window->addAction(reg.action(def.id))`.
  `CommandPalette` 는 registerDefaults **뒤에** 만들어야 Ctrl+K(app.palette)에 스스로 붙는다. 작업 공간 · 선택 · PTZ 모드가 바뀔 때 `setActiveScopes`.
- F1 도움말 화면(2차)은 `groupedByScope()` 를 쓰고, 지금 키는 `key(id)` 로 읽는다(ActionDef.default_key 는 기본 키).
- QTest::keyClicks 는 한글을 보낼 수 없다(Latin-1 로 바꿈) — 한글 입력 시험은 `QLineEdit::setText` 로 한다(textChanged 로 갱신).

## 검증(이 세션에서 돌린 것)
- `cmake --build build/check --config Release --parallel --target nvr_client_actions_test`(구성은 `$TEMP/build.ps1` — check.ps1 과 같은 cmake 인자) → 오류 0 · `warning C` 0.
- `build/check/bin/Release/nvr_client_actions_test.exe`(PATH 에 Qt · ffmpeg bin, QT_QPA_PLATFORM=offscreen) → 17/17 통과. `--gtest_repeat=10 --gtest_shuffle` → 10회 모두 17/17.
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, 빌드 로그 `warning C` 0,
  "100% tests passed, 0 tests failed out of 384"(actions 17개 포함, ProcessHelper 2개는 원래 Disabled).

## 남은 일
없음(이 카드 범위). F1 도움말 화면 · 메뉴 채우기 · 창에 동작 붙이기는 2차 · c11.
