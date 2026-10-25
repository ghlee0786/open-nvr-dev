# PLAN — c1 S0 로그인 · 화면 잠금 · 조작 잠금 덮개(S1-18)

## 목표
설계 문서 S0 · SB 흐름 · `docs/designs/wireframes/Login.dc.html` 대로
(1) 로그인 대화 상자(`src/app/login_dialog.*`)를 S0 요소 ID 대로 다시 꾸민다 — 서버 목록 · 주소, 사용자, 비밀번호,
로그인 중 · 실패 · 잠김 · 서버 전환 중 상태, 인증서 지문 경고. `loginUser` · `loginPassword` 와 Return 로그인 유지.
(2) 화면 잠금 — 기본 동작 app.lock(Ctrl+Alt+L) · 의도 `session.lock` → 주 창 전체 덮개 `S0-lock`(영상 가림, 비밀번호 재인증,
다른 사용자로 로그인, 유휴 자동 잠금 — 설정 값, 시험은 짧게 주입).
(3) 조작 잠금 덮개 `S1-18` — 의도 `session.controlLock {on}`, 영상은 보이고 조작만 막음, 재인증 해제, `ctx.host->overlayParent()` 위.
시험: `tests/screens_login`(offscreen, 조건 대기), E2E `e2e/scenarios/s0-*.json`(실서버) + 캔버스 S0 비교.

## 배경(앞 시도)
- 같은 카드의 앞 시도 두 번(커밋 7b24d75 · adf4909, 합친 커밋 0ef2fdf · 50ad04f)은 통합 뒤 검사 실패(부하성 흔들림 · 짧은 상한)로 되돌려졌다(aadde70 · de2fbf7).
  그 코드(LoginScreen · LockManager · 규칙)를 출발점으로 삼되, 이번 목표(의도 이름 `session.lock` · `session.controlLock`, 덮개 이름 `S0-lock` · `S1-18`,
  기본 동작 app.lock 재사용)에 맞춰 새로 썼고 비밀번호 변경 단계(S0-05)는 목표에 없어 뺐다(DECISIONS 9).
- 이번에는 서버에 `/auth/unlock` · `/auth/lock` · `/auth/activity` 가 있다(apps/nvr-server/src/api/routes_auth.cpp).
- 시험의 모든 비동기 확인은 `test::waitUntil(pred, 30000)` — 고정 sleep · 짧은 상한 없음.

## 코드 위치
- `apps/nvr-client/src/screens/login/login_rules.{h,cpp}` — classifyFailure(코드 · 상태 · 본문 details.remaining · locked_until_us) · badCredentialsText · remainingText · 최근 서버(client.ini `login/recent_servers`) · knownNodes(nodes.json) · idleLockMinutesOverride(client.ini `lock/idle_minutes`).
- `apps/nvr-client/src/screens/login/caps_lock_{win,linux}.cpp` — capsLockState.
- `apps/nvr-client/src/screens/login/login_screen.{h,cpp}` — LoginScreen(`S0`): 로그인 단계(S0-01 · S0-01-nodes · S0-01-fingerprint · S0-02 · S0-02-caps · S0-03 · S0-03-locked · loginSubmit) · 잠금 단계(S0-06-*) · 진행 줄(S0-status). 속성 `mode`(signin|lock) · `loginState`(idle|busy|switching|bad_credentials|locked|fingerprint|other).
- `apps/nvr-client/src/screens/login/lock_manager.{h,cpp}` — LockManager(`lockManager`): 의도 · app.lock 연결 · 유휴 타이머 · 앱 이벤트 필터 · 해제(전용 RestClient) · 다른 계정으로 로그인 · 활동 신호.
- `apps/nvr-client/src/screens/login/install.cpp` — `new LockManager(ctx, ctx.host)`.
- `apps/nvr-client/src/app/login_dialog.{h,cpp}` — LoginScreen 을 담은 QDialog(API 유지 + setFailure · setStatus · screen · rememberFailure), confirmServerFingerprint(카드 모양, objectName 유지).
- `apps/nvr-client/src/app/app_controller.{h,cpp}` — start() 가 `loginProgress`(로그인 중) 대화 상자를 띄우고 상태가 LoggingIn 을 벗어나면 닫음, loginFailed → LoginDialog::rememberFailure.
- 시험 `apps/nvr-client/tests/screens_login/login_test.cpp`, `apps/nvr-client/tests/app/app_test.cpp`(LoginProgressDialogFollowsSession 추가).
- E2E `apps/nvr-client/e2e/scenarios/s0-login.json` · `s0-screen-lock.json` · `s0-control-lock.json`.

## 진행
- [x] 조사(설계 S0 · S1-18 · 와이어프레임 · 서버 auth 라우트 · 앞 시도)
- [x] 규칙 · 화면 · 대화 상자 · 잠금 관리자 · install · AppController
- [x] offscreen 시험 작성
- [x] 빌드 · 시험 통과
- [x] (사용자 지시 추가) 되돌려진 앞 구현 0ef2fdf · 50ad04f 를 옮겨 쓴 범위 · 새로 쓴 부분 기록 — DECISIONS 12
- [x] check.ps1 와 같은 빌드 · ctest(아래 — 구성 단계는 공용 vcpkg 잠금 때문에 건너뜀)
- [x] E2E(실서버 + 더미 카메라) 세 시나리오 통과 · 캔버스 S0 비교

## 결정
DECISIONS.md 1–12.

## 검증 기록
- `cmake --build build/check --config Release --target nvrcli` → 경고 없이 성공(내 파일).
- `cmake --build build/check --config Release --target nvr_client_screens_login_test nvr_client_app_test` → 성공.
- `build/check/bin/Release/nvr_client_screens_login_test.exe`(QT_QPA_PLATFORM=offscreen) → `[  PASSED  ] 15 tests`(LoginTest 5 · LockTest 10).
- 흔들림 확인: 같은 실행 파일을 8개 프로세스 동시 × 3회(24회, 다른 작업자 빌드가 함께 도는 중) → 24/24 `PASSED 15 tests`.
- `build/check/bin/Release/nvr_client_app_test.exe` → `[  PASSED  ] 4 tests`(새 LoginProgressDialogFollowsSession 포함, 기존 EndToEnd · ScreensInstalledAfterLoginBuildMenu 그대로 통과).
- 첫 세션의 check.ps1 · e2e.ps1 는 공용 vcpkg 잠금(`vcpkg-running.lock: waiting to take filesystem lock`)에서 30분 넘게 기다렸다(다른 작업자들의 check.ps1 이 줄 서 있음).
  이 작업이 띄운 그 두 프로세스(와 자식 cmake · vcpkg)를 멈추고, 이미 구성된 build/check 로 check.ps1 의 나머지 단계를 그대로 돌렸다:
  - `cmake --build build/check --config Release --parallel 16` → 종료 코드 0.
  - `ctest --test-dir build/check -C Release --output-on-failure --timeout 300 -LE perf`(QT_QPA_PLATFORM=offscreen, Qt · FFmpeg PATH — check.ps1 과 같음)
    → `99% tests passed, 1 tests failed out of 993`. 실패한 것은 서버 쪽 `EditionServer.DevServerUsesArgumentsAndMakesSelfSignedCertificate`(서버 로그에서
    `server.dev_self_signed` 줄을 찾지 못함 — 클라이언트와 무관). `ctest -R DevServerUsesArguments --repeat until-pass:3` → 다시 돌리면 통과(흔들림).
    이 실행에서 LoginTest 5 · LockTest 10 · AppTest 4(LoginProgressDialogFollowsSession 포함) · RealServer.LoginLayoutAndLiveVideoFromServerProcess 모두 통과.
- E2E: `cmake --preset e2e` 는 이 PC 에서 실패한다(프리셋이 VS 2022(v143) 생성기를 고정하는데 VS 2026 만 설치됨 — 이 카드와 무관).
  build/e2e 는 이 작업의 쓰기 범위 밖이라, 같은 캐시 값(`NVR_EDITION=dev NVR_PRESET=e2e NVR_BUILD_TESTS=OFF NVR_E2E_DRIVER=ON`)에 생성기만 `Visual Studio 18 2026` 으로
  `$TEMP\e2e` 에 구성 · `nvr-server nvr-client` 를 빌드했다. `scripts/e2e.ps1` 사본(`$TEMP\e2e-s0.ps1`)에서 `$root` · `$buildDir`(위 폴더를 가리키는 상대 경로) · e2e-compare 경로만 바꿔 `-NoBuild` 로 실행:
  - `-Scenario "apps/nvr-client/e2e/scenarios/s0-*.json"` → 종료 코드 0. s0-control-lock 23/23 · s0-login 17/17 · s0-screen-lock 32/32 통과(data/e2e/results.json).
  - 같은 실행 환경에서 s1-smoke 10/10 통과(로그인 흐름 회귀 없음). 글로브를 잘못 넓게 줘서 s1-live-* 넷도 같이 돌았는데 모두 실패했다(S1-10 칸 · S1-13 · 타임라인 레인 —
    데모 화면 구성의 "탭 1" 이 비어 있어 칸 · 레인을 찾지 못함). 잠금은 걸려 있지 않았고 로그인 · 잠금 코드를 거치지 않는다. 기준선(변경 전)에서 다시 돌려 보지는 않았다.
- 비교 이미지 `data/e2e/compare/s0-login-S0.png`(캔버스 S0 처음 상태 = 로그인 실패 · 클라이언트 실패 상태, 직접 열어 봄): 카드 · 서버 · 사용자 ID · 비밀번호(빨간 테두리) · "✕ 비밀번호가 맞지 않습니다" · 로그인 버튼 · 테마 전환이
  같은 모양 · 색이다. 다른 점: 제품 이름(Open NVR), 서버 칸이 이름 있는 목록 대신 주소 편집 콤보, 노드 줄 없음(nodes.json 없음), 횟수 (3/5) 없음(DECISIONS 5), 카드가 조금 위(아래 여백 2:1).
- `data/e2e/s0-control-lock/control-lock.png`: AppBar 아래 acb 띠 "조작 잠김 · 관제석 <PC> · 시각 부터 · ? · [비밀번호] [잠금 해제] [다른 사용자로 로그인]", 라이브 · 이벤트 패널은 그대로 보인다.

## 남은 일(이 카드 밖)
- 기반: `net::ApiError` 에 응답 details(로그인 실패의 remaining · locked_until_us) — DECISIONS 5.
- 기반(선택): 로그인 후보 노드를 바꿀 때 신호 — DECISIONS 6.
- 서버(선택): 차단 없이 잠금 감사만 남기는 `/auth/lock` — DECISIONS 2.
- 리소스: `res/icons/lock.svg` — DECISIONS 11.
- 타일 카드: T13(자물쇠) · 잠금 중 흐림은 `lockManager` 의 `lockChanged` 를 받아서 — DECISIONS 7.
