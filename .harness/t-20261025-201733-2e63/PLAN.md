# PLAN — S19 이벤트 규칙(factory f-20261025-175157-cdd2 · 카드 c9)

## 목표
설계 문서 S19 · wireframes/EventRules.dc.html 대로 `apps/nvr-client/src/screens/rules` 에 설정 페이지 'rules'(objectName `S19`)를 만든다.
규칙 목록(사용/중지 · 검색) · 편집기(트리거 = 이벤트 종류, 조건 = 카메라/그룹 · 일정, 동작 = 알람 · 녹화 · 프리셋 · 릴레이 · 웹훅 · 메일/SMS)
· 시험 실행(드라이런) · 저장 검증 오류 · 삭제와 일괄 중지(영향 범위 · 사유 · 2차 확인) · 권한 없음 = 비활성 + 툴팁 · 의도 `rules.open {rule_id?, camera?}`.
installers.h 는 선언 1줄 + installAll 호출 1줄만. 시험 tests/screens_rules(가짜 서버 · 조건 대기), E2E `s19-*.json`(보드 EventRules 비교).

## 진행
- [x] 조사 — 설계 S19 · 캔버스 EventRules · PRD(`GET/POST/PUT/DELETE /event-rules`, event_rules 열, event.rule.manage) · 서버(라우트 없음 확인) · S12/S16 관례
- [x] `rules_logic.{h,cpp}` — 순수 계산(JSON ↔ Rule · 트리거/동작 목록 · 카메라 범위 풀기 · 요약/검색 · 검증 · 시험 이벤트 고르기 · 드라이런)
- [x] `rules_page.{h,cpp}` — 화면(S19-01 목록 · S19-02 트리거 · S19-03 조건 · S19-04 동작 · S19-05 시험 실행 · S19-06 삭제 · 띠 3종 · 상태)
- [x] `install.cpp` + installers.h 두 줄 — 설정 페이지 'rules' · 의도 rules.open
- [x] `tests/screens_rules` — 순수 계산 7개 · 화면 15개(가짜 서버 · 조건 대기)
- [x] E2E `apps/nvr-client/e2e/scenarios/s19-rules.json`(보드 S19 = EventRules 비교)
- [x] E2E 실제 실행 — s19-rules 50/50 통과(아래 '검증')
- [x] scripts/check.ps1 전체 — 1038개 중 무관한 기존 흔들림 2개만 실패(아래 '검증')

## 코드 위치 · 구조(새로 온 사람용)
- `src/screens/rules/install.cpp` — `installRules(ctx)`: `addSettingsPage("rules", "이벤트 규칙", "이벤트", …)`(처음 열 때 만듦),
  `registerIntent("rules.open")` → settings.open {page:"rules"} → `RulesPage::setCameraFilter(camera)` · `openRule(rule_id)`. 메뉴 항목 없음(결정 7).
- `src/screens/rules/rules_logic.*` — 서버 JSON 모양(결정 2)은 `ruleFromJson` · `ruleToJson` 에만 있다. 트리거 목록 `triggerCatalog()`(type = 서버 이벤트 type).
  `Directory` = 지역 트리 · 그룹 구성원 · 카메라(범위 계산). `validate` 의 field: name · triggers · scope · schedule · actions · action-<n>.
  `pickTestEvent`: 트리거+범위가 맞는 최근 실제 이벤트 → 트리거만 맞는 것 → 가상 이벤트. `dryRun`: 트리거 · 카메라 · 일정 판정(자정 넘김은 시작 요일 기준).
- `src/screens/rules/rules_page.*` — `RulesPage(Deps{rest, session, now})`.
  - 불러오기: `GET /event-rules` + `/regions` · `/groups` · `/cameras`. 404·405·501 = 목록만 server_pending(초안 · 드라이런 가능, 저장은 실패 띠 — 결정 1), 403 = 권한 없음 카드, 그 밖 = 오류(다시 시도).
  - 편집: draft_ 와 base_ 비교로 dirty(새 규칙은 id 가 비어 늘 dirty). 편집 중에는 다른 규칙 고르기 · [+ 규칙] · [선택 중지] 를 막는다.
  - 저장: 검증 → `POST /event-rules`(새) / `PUT /event-rules/{id}`. 400·422 는 '저장할 수 없습니다' 띠, 그 밖 실패는 '✕ 저장 실패' 띠([다시 저장] [버리기], 편집 유지).
  - 삭제: DangerConfirm(영향 = 범위 · 일정 · 동작 수, 사유, 이름 입력) + [끄기만](S19-06-offInstead) → `DELETE /event-rules/{id}` 본문 `{reason}`.
  - 일괄 중지: 행 체크 → [선택 중지 n] → DangerConfirm(대상 '규칙 n개', 영향 카메라 수) → 규칙마다 `PUT {…, enabled:false, reason}`. 일부 실패면 실패 띠에 이름 · 이유.
  - 시험 실행: `GET /api/v1/events?limit=200` → pickTestEvent → dryRun. 서버에 아무것도 쓰지 않는다(읽기 전용도 가능).
  - 서버 전환: `SessionManager::stateChanged(Reconnecting)` → '⟳ 서버 전환 중 · 저장 잠김', `sessionRestored` 에 편집 중이 아니면 다시 받기.
- E2E · 시험이 보는 이름 · 속성: `S19`, `S19-state` · `S19-01-state`(screenState), `S19-status`{saveState: none|saved|dirty|invalid|saving|failed|readonly},
  `S19-01-row-<n|new>`{ruleId, ruleEnabled, priority, selected} · `S19-01-name-<n>` · `S19-01-on-<n>` · `S19-01-desc-<n>` · `S19-01-check-<n>`,
  `S19-01-add` · `S19-01-search` · `S19-01-camera` · `S19-01-bulk`, `S19-name` · `S19-on` · `S19-prio-critical|high|normal`,
  `S19-02-row-<i>`{trigger} · `S19-02-pick` · `S19-02-add` · `S19-02-remove-<i>`, `S19-03-scope-pick` · `S19-03-scope-add` · `S19-03-scope-text` · `S19-03-always` · `S19-03-day-<1..7>` · `S19-03-from` · `S19-03-to`,
  `S19-04-row-<i>`{action, error} · `S19-04-pick` · `S19-04-add` · `S19-04-<pre|post|camera|preset|output|seconds|url|to>-<i>`,
  `S19-05`{testState: running|done} · `S19-05-run` · `S19-05-event`{real} · `S19-05-verdict`{pass} · `S19-05-step-<i>`{ok} · `S19-05-act-<i>`,
  `S19-06-delete` · `S19-06-offInstead`, 띠 `S19-failed`(+`-text` · `S19-retry` · `S19-discard`) · `S19-errors`{count} · `S19-toast`.

## 결정
DECISIONS.md — 서버 API 없음 처리 · JSON 모양 · 드라이런 위치 · 조건/동작 범위 · 권한 표시 · 사용/중지 · 메뉴 · rules.open {camera}.

## 발견
- 서버(apps/nvr-server)에 `/event-rules` 라우트가 없다(grep 확인). 서버가 실제로 내는 이벤트는 camera.online · camera.offline · camera.auth_failed · camera.clock_skew · recording.integrity.
- `QTest::keyClicks` 에 한글을 주면 Qt 시험 도구가 프로세스를 멈춘다(0xC0000409) — 시험은 글자를 실은 QKeyEvent 를 직접 보낸다(typeText).
- 레이아웃이 있는 부모에 나중에 더한 행은 다음 이벤트 처리 때 보이고 크기가 생긴다 — 시험은 높이 · 보임을 조건 대기한 뒤 누른다.
- e2e 프리셋(CMakePresets.json)은 생성기가 "Visual Studio 17 2022" 로 고정이라 VS 18 만 있는 이 PC 에서 `scripts/e2e.ps1` 의 빌드가 실패한다(S16 카드와 같은 발견) — 공용 파일이라 이 카드는 고치지 않는다.

## 검증(이 세션에서 돌린 명령과 결과)
- 구성: check.ps1 과 같은 `cmake -S . -B build/check -G "Visual Studio 18 2026" -A x64 -DNVR_DEPS=…` → 성공.
- `cmake --build build/check --config Release --target nvrcli` → rules_logic.cpp · rules_page.cpp 경고 · 오류 없음.
- `QT_QPA_PLATFORM=offscreen build/check/bin/Release/nvr_client_screens_rules_test.exe` → **22 tests PASSED**(RulesLogic 7 · RulesPageTest 15).
- 흔들림: 같은 실행 파일 3개 동시에 `--gtest_repeat=4 --gtest_shuffle` → 3 × 4회 모두 22/22 통과(종료 코드 0).
- 영향 확인: nvr_client_ui_test 18(hex 금지 grep 포함) · app_test 3 · actions_test 22 · screens_host_test 5 · screens_shortcuts_test 9 — 모두 통과.

- E2E(헤디드 · 실서버 + 더미 카메라 10대 + 실제 클라이언트): **s19-rules 50/50 통과(7.2초)** — 목록 server_pending → [+ 규칙] → 트리거 없이 저장 = 검증 오류(count 1 · 요청 없음)
  → '카메라 연결 · 서버' 트리거 → 오류 사라짐 → 시험 실행 ✓ 통과(더미 카메라의 실제 camera.online 이벤트) → 비교 이미지 → 저장 = '서버 준비 중 · POST /api/v1/event-rules'
  실패 띠(편집 유지) → 버리기. 비교 이미지에서 요일 단추 글자가 잘리는 것을 보고 고친 뒤(QPushButton[day] 안쪽 여백 0) 다시 돌려 통과.
  - 실행 방법(재현용): e2e 프리셋이 VS 2022 고정이라(발견 4) `$TEMP\e2e-build` 에 `cmake -G "Visual Studio 18 2026" -A x64 -DNVR_PRESET=e2e -DNVR_BUILD_TESTS=OFF
    -DNVR_E2E_DRIVER=ON -DNVR_EDITION=dev -DNVR_DEPS=<nvr-deps> -DVCPKG_MANIFEST_INSTALL=OFF -DVCPKG_INSTALLED_DIR=<worktree>/build/check/vcpkg_installed` 로 빌드하고,
    작업 트리 밖에 쓰지 않도록 `scripts/e2e.ps1` · `.dev/run-demo.ps1` 복사본을 `$TEMP` 에 두어 빌드 · 데이터(data/demo) · 산출물(data/e2e) 경로를 모두 `$TEMP\e2e-data` 로 바꿔 `-NoBuild` 로 돌렸다.
    포트는 스크립트가 빈 포트를 고른다. 끝난 뒤 남은 nvr-server · onvif-sim 프로세스 없음 확인.
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 8: **1038개 중 2개 실패** — `RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus`(S11, S16 카드도 기록한 기존 흔들림 —
  단독 `ctest --repeat until-fail:3` 에서 3번째에 다시 실패) · `MediaTlsTest.OneTicketConnectionOpensTwoCamerasWithPerOpenTickets`(서버 Media, 단독 3/3 통과 = 전체 실행 부하 흔들림).
  둘 다 이 카드의 코드를 부르지 않는다. S19 시험 22개(ctest 항목)는 전체 실행에서도 모두 통과.

## 남은 일 · 이유
- 서버 `/event-rules` CRUD · 규칙 평가 · 감사 — 쓰기 범위 밖(결정 1). 서버가 내면 화면은 그대로 목록 모드로 바뀐다.
- 설계 S19-03 의 객체 · 지속 · 억제 · 무장 조건, S19-04 레이아웃 전환, ONVIF 미지원 토픽 회색, S19-06 최근 7일 통계 · 전후 비교, S19-05 '실제 출력 포함' — 서버 계약이 없어 넣지 않음(결정 3 · 4).
- 메뉴 항목 — tests/app 단언이 풀리면(결정 7).
