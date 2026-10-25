# PLAN — 클라이언트 묶음(39195e8) 뒤 실패한 클라이언트 시험 5건 고치기

## 목표
main 에 클라이언트 화면 20장 묶음(39195e8)이 들어간 뒤 `scripts/check.ps1` 에서 실패하던 5건을 통과시킨다:
AppTest.EndToEndLiveLayoutAndFailover · MediaTypes.MetaTypesThroughQVariant · S6Fidelity.GrabSearchAndEvidence ·
LiveGrab.States · LiveHandlersWithLogin.ControlLockDimsControlsAndRestores. 완료 = check.ps1 종료 코드 0.

## 진행
- [x] 처음 검사(`$TEMP/check1.log`): 1753 중 4 실패(MediaTypes 는 아래 1번 수정이 이미 빌드에 들어가 통과) — AppTest · S6Fidelity ·
      LiveHandlersWithLogin.ControlLock… · LiveGrab.States
- [x] 1. MediaTypes — `ResourceMetric` 에 `value` 가 `percent` 와 `detail` 사이에 끼어(헬스 화면 작업) 시험의
      `ResourceMetric{kind, percent, detail, items}` 집합 초기화가 한 칸씩 밀렸다("D: 91%" → value, items 는 비고 detail 은
      `QLatin1String(first, last)` 로 엉뚱하게 초기화). → `value` 를 구조체 맨 끝으로 옮김(`src/common/resource_types.h`).
      `.value =` 로만 쓰는 곳(health_logic · 시험)은 영향 없음.
- [x] 2. LiveGrab.States · LiveHandlersWithLogin.ControlLock… — 조작 잠금 띠(S1-18) 충돌. 라이브 카드의 `ControlLockBand` 는
      옛 LockManager(띠에 비밀번호 · [해제] 가 바로 있고 아이콘이 숨은 구조)를 가정해 자기 단계(open_)를 따로 들었는데, login 카드가
      LockManager 에 단계를 직접 넣어(닫힘 `S1-18-open` / 열림 폼 `S1-18-form` 기본 숨김, 아이콘 `lock-simple`) 비밀번호 칸이 숨은
      폼 안에 갇혔다 → openUnlock 해도 password · [취소] 가 안 보임. 또 아이콘 · [취소] 가 둘씩 생김.
      → `ControlLockBand` 가 LockManager 의 단계를 따라가게 고침(`src/screens/live/live_lock_band.{h,cpp}`):
        openUnlock = `S1-18-open` 클릭, closeUnlock = `S1-18-close` 클릭, 폼 `S1-18-form` 의 ShowToParent/HideToParent 를
        eventFilter 로 받아 open_ · 겉모양(비밀번호 · 띠의 [취소] `S1-18-close-unlock` · [잠금 해제]/[해제] 글) 맞춤,
        LockManager 의 [취소] `S1-18-close` · [다른 계정으로 로그인] 은 숨김. 띠가 따로 만들던 아이콘은 지우고 LockManager 아이콘에
        `S1-18-icon` 이름을 줌(`src/screens/login/lock_manager.cpp`). `{on:false}`(LockManager 의 openUnlock) 길도 이제 띠가 따라간다.
      docs/designs/fidelity/s1-live.md 의 "공용 변경 요청" 줄을 됨 + 지금 구조로 갱신.
- [x] 3. AppTest — 시험이 옛 동작을 가정. 이벤트가 있는 타일(cam2 motion)에 "녹화 상태 모름" 이 함께 있기를 바랐으나, 캔버스 T3 · T3s
      규칙(docs/designs/fidelity/shared.md T3 줄: "배지는 이벤트 하나 — 평상 REC · '녹화 상태 모름' 은 그 자리를 내준다",
      GridViewTest 의 T3 대조 `모션 14:32:07`)으로 tile_widget 이 바뀌었다. → 시험의 뜻(녹화 상태를 못 받은 카메라는 "녹화 안 됨" 이
      아니라 중립)을 그대로 두고 판정만 지금 설계로: `recordingState()==Unknown` · 배지에 "녹화 안 됨" 없음 · 배지 = 이벤트("motion …").
- [x] 4. S6Fidelity — 두 원인.
      (a) 오프스크린 플랫폼에 글꼴이 하나도 없어(QFontInfo family "" · pixelSize -1, 모든 글자 12px 네모) "최근 7일" 이 60px 로
          재어져 칩 4개(240px)가 237px 줄을 넘고, 단계 알약도 줄이 바뀜. 다른 대조 시험(emap · audit · region_group · export_grab)의
          관례대로 시험 시작에 맑은 고딕 · Segoe UI · Consolas 를 `QFontDatabase::addApplicationFont`(있으면)로 올림.
      (b) 주 창 상태 표시줄의 ? 는 이름이 `statusHelp`(셸 작업, docs/designs/fidelity/README.md "상태 표시줄 ? 의 이름은 statusHelp
          (새 — E2E 가 다른 helpButton 과 구분)", 모양은 theme.cpp QSS 가 helpButton 과 같게) — 시험은 창의 모든 ? 가 `helpButton`
          이길 바랐다. → 그 하나만 이름 판정에서 빼고 지름(kHelpButton) 판정은 모두에 그대로.
- [x] 5. 전체 검사 다시(`$TEMP/check2.log`) — 결과는 아래 "검증".

## 검증(명령 · 결과)
- `scripts/check.ps1`(수정 전, 1번만 빌드에 들어감): `99% tests passed, 4 tests failed out of 1753` — AppTest · S6Fidelity · ControlLock · LiveGrab.
- 수정 뒤 대상만 빌드: `cmake --build build/check --config Release --target nvr_client_screens_event_search_test nvr_client_screens_live_test nvr_client_app_test nvr_client_common_test` → 오류 0.
- `nvr_client_common_test --gtest_filter=MediaTypes.*` → PASSED 1.
- `nvr_client_screens_live_test --gtest_filter=LiveGrab.States:LiveHandlersWithLogin.*` → PASSED 3(전에는 password/cancel isVisible false 로 실패).
- `nvr_client_app_test`(전체) → PASSED 4.
- `nvr_client_screens_event_search_test`(전체) → PASSED 52.
- `scripts/check.ps1` 두 번째(모든 수정 뒤, 전체 빌드 + ctest): `100% tests passed, 0 tests failed out of 1753`, 종료 코드 0.

## 최종
완료. 남은 일 없음. (login_test · camera_tree_test 의 S1-18 시험도 두 번째 전체 검사에서 함께 통과 — LockManager 구조는 그대로다.)

## 새로 온 사람을 위한 맥락
- 클라이언트 시험은 `apps/nvr-client/tests/<폴더>` → 실행 파일 `build/check/bin/Release/nvr_client_<폴더>_test.exe`. 직접 돌릴 때는
  PATH 에 `nvr-deps/ffmpeg/bin` · `nvr-deps/Qt/6.*/msvc2022_64/bin`, `QT_QPA_PLATFORM=offscreen`.
- 오프스크린은 시스템 글꼴을 못 찾는다 — 글 폭으로 배치를 판정하는 시험은 글꼴을 직접 올려야 한다(위 4a).
- 조작 잠금: 덮개 · 단계 · 해제는 `screens/login/lock_manager.cpp`(buildControlCover), 라이브 화면 모양(빈 도구줄 밀어 내기 ·
  [취소] 이름 · 글)은 `screens/live/live_lock_band.cpp`. login_test 는 LockManager 자체 구조를, live 시험은 띠가 붙은 모양을 본다.
