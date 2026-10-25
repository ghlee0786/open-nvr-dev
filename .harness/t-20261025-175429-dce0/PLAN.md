# PLAN — S16 알람 콘솔(factory f-20261025-175157-cdd2 · 카드 c7)

## 목표
설계 문서 S16 · wireframes/Alarm.dc.html 대로 `apps/nvr-client/src/screens/alarm` 에 알람 콘솔(objectName `S16`)을 만든다.
실시간 대기열(심각도 · 오래된 순, 소리 · 깜빡임 설정) · 상세(관련 카메라 미리보기 · `playback.open` 재생) · 확인(`alarm.ack`) ·
모두 확인(`alarm.ack_all`, 영향 범위 + 2차 확인) · 처리 · 종결(메모 필수) · 담당자 지정 · 이력 필터 · 의도 `alarm.console` · `alarm.resolve`
· 화면이 활성일 때 `Scope::Alarm` · 화면 상태(권한 없음 · 빈 상태 · 오류 · 서버 전환 중 · 저장 실패) · 시험 tests/screens_alarm · E2E s16-*.json.

## 진행
- [x] 설계 · 와이어프레임 · PRD 계약 · 기존 화면 관례 조사(S18 health · S12 roles · S1 event_panel · privacy 라이브 미리보기)
- [x] `alarm_logic.{h,cpp}` — 순수 계산(알람 행 해석 · 목록 모양 · 이벤트 60초 묶음 · 정렬 · 자동 상위 보고 · 대기 표기 · 모두 확인 영향 범위 · 처리 내역 필터)
- [x] `alarm_console.{h,cpp}` — 화면(S16-00 머리 · S16-01 대기열/처리 내역 · S16-02 상세 · S16-04 처리 · S16-05 알람 표시)
- [x] `install.cpp` — 별도 창 "alarm"(메뉴 없이 — 결정 4) · 의도 2개 · 동작 연결(alarm.ack · alarm.ack_all + F9 · F10 · F12) · Scope::Alarm · SSE 심각 알람이면 창 띄우기
- [x] `tests/screens_alarm` — 순수 계산 9개 · 화면 16개(가짜 서버 · 조건 대기)
- [x] E2E `apps/nvr-client/e2e/scenarios/s16-alarm.json`(보드 Alarm 비교)
- [x] E2E 실제 실행 결과 — 39/39 통과(아래 '검증')
- [x] scripts/check.ps1 전체 — 1002개 중 무관한 기존 흔들림 1개만 실패(아래 '검증')

## 코드 위치 · 구조(새로 온 사람용)
- `src/screens/alarm/install.cpp` — `installAlarm(ctx)`. `window->addToolWindow("alarm", "알람 콘솔", factory)` — 창은 처음 열 때 만든다.
  `alarm.console {}` → 창 열기(1440×900 이상). `alarm.resolve {alarm_id?|alarm?, event?, camera?}` → 창 열고 `AlarmConsole::focusAlarm`
  (live_screen.cpp 는 키 `alarm` 으로 보낸다 — 둘 다 받는다). 동작 트리거 → 콘솔 함수. `QGuiApplication::focusWindowChanged` · `QApplication::focusChanged`
  · `MainWindow::workspaceChanged`(AppController 가 작업 공간마다 범위를 다시 정한 뒤) 에서 콘솔 창이 활성이면 Scope::Alarm 을 더한다.
- `src/screens/alarm/alarm_console.*` — `AlarmConsole(Deps{rest, session, live, user, now, reload_ms, sound_ms, blink_ms, settings_path})`.
  - 모드: 처음 `GET /api/v1/alarms` → 200 이면 Alarms, 404·405·501 이면 Events(대체 — 결정 1), 403 권한 없음, 그 밖 오류(다시 시도).
  - Events: `GET /api/v1/events?acked=false&from=now-24h&limit=1000` → `alarmsFromEvents`(60초 묶음). 확인은 로컬, 종결 = 묶음 이벤트 모두 `POST /events/{id}/ack {memo}`.
  - Alarms: 확인 · 가져오기 = `POST /alarms/{id}/claim`(모두 확인은 `{reason}`), 조치 완료 = `…/resolve {memo}`, 오경보 = `…/resolve {memo, result:"false_alarm"}`, 상위 보고 = `…/escalate {memo}`.
  - 오늘 처리: Alarms `GET /alarms?state=resolved,false_alarm&from=오늘0시&to=` · Events `GET /events?acked=true&from=오늘0시`.
  - 처리 내역: 기간(오늘 · 24시간 · 7일) · 결과 · 글자 필터 → 같은 목록 API + `matchesHistory`. 두 번 누르면 `playback.open`(−5초).
  - SSE(`SessionManager::sseEvent`): `alarm` → upsert(닫힌 것은 빼고 오늘 처리 +1) · `event`(Events 모드) → 다시 받기 · `reset` → 다시 받기.
  - 서버 전환: `SessionManager::stateChanged(Reconnecting)` → `setSwitching(true)`(머리 "⟳ 전환 중" · "○ 수신 중단 n초"), 그동안 · 또는 연결 실패(http 0 · offline)로
    끝난 확인 · 처리는 `pending_` 에 모았다가 `sessionRestored` → `onSessionRestored` 에서 보낸다. 그 밖 실패 → 띠 `S16-04-fail`([다시 시도] [버리기]), 메모 유지.
  - 소리: `sound_ms` 마다 확인 안 한 ◆ 심각이 있고 소리 켬이면 `QApplication::beep()`. 깜빡임: `blink_ms` 마다 확인 안 한 행의 `flash` 속성.
    설정은 `appDataDir()/client.ini` 의 `alarm/sound` · `alarm/blink`.
  - 라이브 미리보기: `ILiveSource::open(camera)`(privacy 페이지와 같은 방식), 창을 숨기면 닫는다.
- E2E 가 보는 속성: `S16`{pendingCount, hasPending, todayCount, mode(alarms|events), blinking, alarmSound} · 행 `S16-01-row-<n>`{alarmId, severity, acked, owner,
  count, escalated, selected, flash} · `S16-04-status`{saveState: idle|saving|acked|saved|pending|failed} · ScreenState `S16-state` · `S16-01-state` · `S16-01-history-state`.

## 결정
DECISIONS.md 참고(대체 모드 · 확인=담당 · PRD 에 없는 필드 · 메뉴 없음 · F9/F10/F12 · 뺀 범위 · 설정 위치).

## 발견
- 서버(apps/nvr-server)에는 아직 `/alarms` · SSE 라우트(`api/sse.cpp` 비어 있음)가 없다. 이벤트는 ingest 가 `camera.online`(1) · `camera.offline`(2)
  · `camera.auth_failed`(3) · `camera.clock_skew`(2), 재생이 `recording.integrity`(3)를 만든다. 더미 카메라(onvif-sim)의 ONVIF 이벤트 토픽은 서버가 아직 받지 않는다.
  그래서 E2E 의 "더미 카메라 이벤트" 는 서버 시작 때 더미 카메라 연결로 생기는 `camera.online` 이벤트다.
- 서버 `POST /events/{id}/ack` 는 메모를 저장하지 않는다(PRD 는 메모 필수 · 빈 값 400). 대체 모드 처리 내역의 메모가 비는 이유.
- tests/app 이 주 메뉴 하위 메뉴 수를 2개로 고정 — 화면 카드들은 메뉴 항목을 넣지 않는다.

## 검증(이 세션에서 돌린 명령과 결과)
- 빌드: `cmake -S . -B build/check …` 후 `cmake --build build/check --config Release --target nvr_client_screens_alarm_test` → 성공(경고 · 오류 없음).
- `QT_QPA_PLATFORM=offscreen build/check/bin/Release/nvr_client_screens_alarm_test.exe` → **25 tests PASSED**(AlarmLogic 9 · AlarmConsoleTest 16).
- 흔들림: 같은 실행 파일을 3개 동시에 `--gtest_repeat=4 --gtest_shuffle` → 3 × 4회 모두 25/25 통과.
- 영향 확인: nvr_client_app_test 3 · ui_test 18(hex 금지 grep 포함) · actions_test 17 · screens_host_test 5 · screens_live_test 19 — 모두 통과.
- E2E(헤디드 · 실서버 + 더미 카메라 10대 + 실제 클라이언트): **s16-alarm 39/39 통과(21초)** — 이벤트 대체 모드로 `camera.online` 알람 10~19건
  → 고르기 → 확인 → 메모 없이 조치 완료 막힘 → 메모 → 조치 완료(saveState saved) → 모두 확인(dangerConfirm · 사유 · 대상 이름) → 처리 내역 ready.
  비교 이미지 `data/e2e/compare/s16-alarm-Alarm.png`(캔버스 Alarm ↔ 클라이언트), 처리 내역 화면 `data/e2e/s16-alarm/history.png`.
  - 실행 방법 주의: `scripts/e2e.ps1` 의 e2e 프리셋(CMakePresets.json)은 생성기가 "Visual Studio 17 2022" 로 고정이라 VS 18 만 있는 이 PC 에서
    구성이 실패한다(MSB8020 v143 없음). scripts/** · CMakePresets.json 은 이 카드가 고칠 수 없어, `$TEMP` 에
    `cmake -S . -B $TEMP/e2e-build2 -G "Visual Studio 18 2026" -A x64 -DNVR_PRESET=e2e -DNVR_BUILD_TESTS=OFF -DNVR_E2E_DRIVER=ON -DNVR_EDITION=dev
    -DVCPKG_MANIFEST_INSTALL=OFF -DVCPKG_INSTALLED_DIR=<worktree>/build/check/vcpkg_installed`(다른 작업자들이 vcpkg 잠금을 오래 잡아 설치 생략)로
    빌드하고, e2e.ps1 복사본(`$root` · `$buildDir` 만 바꿈)을 `-NoBuild` 로 돌렸다. 프리셋은 check.ps1 의 Find-Generator 처럼 고르게 바꾸는 것이 좋다(공용 파일 — 다른 카드/사람 몫).
  - 첫 실행은 26/39 에서 멈췄다: 모두 확인 대화 상자의 objectName 을 덮어써 `dangerConfirm` 으로 찾지 못함 → 덮어쓰기를 지워 해결.
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 8: **1002개 중 1개 실패** —
  `RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus`(S11 화면 시험, SEH 0xc0000005). 알람 시험 28개(ctest 항목) 포함 나머지는 모두 통과.
  이 시험은 알람 코드를 부르지 않고, 단독으로 `--gtest_repeat=5` 해도 5번 중 1번 같은 접근 위반으로 떨어진다 → 이 카드와 무관한 기존 흔들림(S11 카드/담당 몫).

## 남은 일 · 이유
- S16-03 대응 절차(SOP 체크리스트) · S16-06 교대 인계(/handovers) · S16-02 인접 카메라 · 알람 모니터 지정(S3-05)은 목표 밖이라 넣지 않았다(결정 6).
- 다른 사용자에게 담당 지정 — PRD 에 계약이 없다(결정 2).
- 서버 쪽 `/alarms` · SSE · ack 메모 저장 — 이 카드의 쓰기 범위 밖(결정 1).
- "창" 메뉴 항목 — tests/app 단언이 풀리면(결정 4).
