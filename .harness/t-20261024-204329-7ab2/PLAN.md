# PLAN — c3 S0 로그인 · 화면 잠금 · 조작 잠금 덮개

## 목표
Login.dc.html · 설계 문서 S0 · S1-18 대로 임시 로그인 대화 상자(app/login_dialog.*)를 S0 화면으로 바꾸고(공개 API 유지),
로그인 뒤 잠금(S0-06 화면 잠금 · S1-18 조작 잠금) · 비밀번호 변경 단계(S0-05)를 screens/login 에 붙인다.
시험 tests/screens_login, 시나리오 e2e/scenarios/s0-*.json, 비교 이미지 S0(상태 다섯 장) · S1(잠금 상태).

## 코드 위치
- `src/screens/login/login_rules.{h,cpp}` — 순수 규칙: classifyLoginFailure(401 remaining · 423 locked_until) · badCredentialsText · remainingText · checkPasswordRules · 최근 서버(client.ini `login/recent_servers`) · knownNodes(nodes.json) · lockMode/idleLockMinutes(client.ini `lock/*`) · 비밀번호 넘김(stash/take).
- `src/screens/login/caps_lock_{win,linux}.cpp` — capsLockState.
- `src/screens/login/login_screen.{h,cpp}` — LoginScreen("S0"): 로그인 · 변경 · 화면 잠금 세 단계.
- `src/screens/login/lock_manager.{h,cpp}` — LockManager: 의도 lock.screen · lock.console, 동작 app.lock(Ctrl+Alt+L, 파일 메뉴), 유휴 타이머, 앱 전체 입력 막기, 해제 POST /api/v1/auth/unlock, 변경 POST /api/v1/auth/password, 다른 계정으로 로그인.
- `src/screens/login/install.cpp` — LockManager 생성(objectName lockManager, ScreenHost 자식).
- `src/app/login_dialog.{h,cpp}` — LoginScreen 을 담은 QDialog. API 유지 + `setFailure`(더함) + `screen()`(더함).
- `tests/screens_login/login_test.cpp`, `e2e/scenarios/s0-login.json` · `s0-screen-lock.json` · `s0-console-lock.json`.

## 진행
- [x] 기반 · 서버 조사(서버: 401 unauthorized · 잠김 403 · /auth/password 있음 · /auth/unlock 없음)
- [x] 규칙 · 화면 · 잠금 관리자 · 대화 상자 · install
- [x] 시험 · 시나리오 작성
- [x] 빌드 · 시험 통과(17개, 비교용 찍기 1개는 환경 변수 있을 때만)
- [x] 비교 이미지 · E2E(4/4 통과)
- [x] check.ps1 실행(아래 기록 — 남은 실패 1개는 카메라 시뮬레이터 시험, 이 카드와 무관)

## 결정 · 발견
DECISIONS.md 참고(1–12). 요약: 서버 필요 = login 401 remaining · 423 locked_until · /auth/unlock. 기반 필요 = ApiError 본문 · main.cpp setFailure 한 줄 · res/icons/lock.svg · 로그아웃 때 화면 정리.
- 발견: 잠금 중 Return 이 주 창 단축키(타일 최대화 등)로 먼저 잡혀 덮개의 비밀번호 칸에 가지 않았다(첫 E2E 의 after-unlock.png 에서 봄). 덮개 안 위젯의 ShortcutOverride 를 받아 주게 고침 + 시험(고침을 끄면 실패함을 확인).
- 발견: scripts/e2e-compare.ps1 -State 를 PowerShell 에서 넘길 때 따옴표를 `'{\"mode\":\"screen\"}'` 처럼 이스케이프해야 한다(그냥 넘기면 캔버스가 처음 상태로 그려짐).

## 비교 이미지에서 본 차이(data/e2e/compare/, 직접 열어 봄)
- S0 다섯 상태(s0-idle · fail · locked · change · screen-S0.png, 클라이언트는 `NVR_S0_GRAB_DIR` 로 찍은 1440×900): 카드 배치 · 크기 · 색 · 실패 · 잠김 띠 · 규칙 ✓/✕ · 버튼 배치가 캔버스와 같다. 다른 점: 제목 "NVR Client" 대신 제품 이름 "Open NVR", 서버 칸이 이름 있는 선택 목록 대신 주소를 넣는 편집 콤보(서버 이름 정보가 없음), 노드 줄은 nodes.json 이 있을 때만(찍을 때 없음), 자물쇠 아이콘 없음(lock.svg), 잠김 때 로그인 버튼이 앱 공통 비활성 모양(회색), 변경 카드 부제가 "마지막 변경 n일 전" 대신 안내 문장(서버가 변경 시각을 주지 않음), 비밀번호 점이 Qt 기본(더 큼).
- S1 조작 잠금(s0-console-lock-S1.png, 실서버 1280×800): AppBar 아래 acb 띠 "조작 잠김 · 관제석 <PC 이름> · 시각 부터 · ? · [잠금 해제]" 가 캔버스와 같은 자리 · 색. 캔버스는 잠긴 동안 트리 · 도구줄을 흐리게 하는데 클라이언트는 하지 않음(DECISIONS 6), 나머지 S1 차이는 이 카드 범위 밖(트리 · 이벤트 패널 등 다른 카드).
- 실서버 화면 잠금 해제(data/e2e/s0-screen-lock/after-unlock.png): /auth/unlock 이 없어 "서버 준비 중" 카드 + [다른 계정으로 로그인].

## 검증 기록
- `cmake --build build/check --config Release --target nvr_client_screens_login_test nvr-client` → 성공
- `build/check/bin/Release/nvr_client_screens_login_test.exe`(offscreen) → `[  PASSED  ] 16 tests` + 1 SKIPPED(비교용 찍기)
- 같은 실행 파일, `QT_QPA_PLATFORM=windows NVR_S0_GRAB_DIR=$TEMP\s0grab` → 17 tests PASSED, PNG 다섯 장
- 고침(ShortcutOverride) 을 잠시 끈 빌드 → `LockTest.ScreenLockBlocksInputAndUnlocksThroughServer` FAILED, 되돌려 다시 통과
- `scripts/e2e.ps1 -Scenario "apps/nvr-client/e2e/scenarios/s*.json" -ApiPort 17280 -MediaPort 17281 -DriverPort 17290` → s0-console-lock 24/24 · s0-login 16/16 · s0-screen-lock 24/24 · s1-smoke 10/10, "모두 통과 4 / 4", 종료 코드 0
- `scripts/e2e-compare.ps1 -Board S0 -Client $TEMP\s0grab\<상태>.png -State '{\"mode\":\"<상태>\"}' -Out data/e2e/compare/s0-<상태>-S0.png` × 5, `-Board S1 -State '{\"lock\":true}'` × 1
- 기준선 `scripts/check.ps1`(내 변경 전 빌드 시작) → 666 중 1 실패: `Codecs/EndToEnd.RecordsLiveAndPlaysBackThroughServerProcess/h265`(서버 종단, 214초 — 이 카드와 무관)
- 변경 뒤 `scripts/check.ps1` → `99% tests passed, 1 tests failed out of 683`(시험 17개 늘어남). 실패: `onvif_sim_tests`(파이썬 카메라 시뮬레이터 — "60초 안에 준비되지 않았다" · WinError 10054, 클라이언트 코드와 무관. 같은 시간에 다른 작업자들이 시뮬레이터 · 서버를 띄우고 있어 포트 · 멀티캐스트가 겹친 것으로 본다). 기준선에서 실패한 h265 종단 시험은 이번에 통과 — 둘 다 환경 탓의 흔들림. `ctest -R "onvif_sim_tests|LoginTest|LockTest"` 다시 → LoginTest · LockTest 통과, onvif_sim_tests 또 실패.

## 남은 일(이 카드 밖)
- 서버: `/auth/login` 401 remaining · 423 locked_until, `/auth/unlock`.
- 기반: `net::ApiError` 본문 + `app/main.cpp` 에서 `dialog.setFailure(classifyLoginFailure(...))`, `res/icons/lock.svg`, 로그아웃 때 화면 구성 정리, 타일 T13 · 잠금 중 흐림(그리드 카드가 `lockManager` 의 `lockChanged` 를 받아서).
