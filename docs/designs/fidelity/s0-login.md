# S0 로그인 · 화면 잠금 · 조작 잠금 덮개(S1-18) — 대조 기록

## 1. 기준
- 보드: Login.dc.html(canvas.json "S0 로그인") · 캔버스 1440×900 · 배율 1. Main.dc.html(canvas.json "S1 라이브 관제") 상태 보기 '조작 잠금'(S1-18 띠)
- 문서: 설계 문서 "S0 로그인 · 화면 잠금"(S0-01–06) · S1-18 · T13 · 공통 규칙(잠금 · 화면 상태 · 위험 동작), 디자인 시스템 3절(의미 색 · 모양 짝) · 4절(글자) · 버튼 3종 · 11절(C-Help)
- 서버 계약(PRD): `POST /api/v1/auth/login`(`must_change_password` · `password_expired` · `session.lock_mode`) · `/auth/lock` · `/auth/unlock {password}` · `/auth/password {old_password,new_password}` · `/auth/logout` · 400 `weak_password{violations}` · 401 `invalid_credentials{remaining}` · 423 `account_locked{locked_until_us}` · R8.5 조합 규칙
- 클라이언트: 브랜치 cs/s0-login(client-batch 763587f 기준). 비교 PNG 는 offscreen grab 시험 `tests/screens_login/login_grab_test.cpp`
  (`QT_QPA_FONTDIR=C:\Windows\Fonts NVR_GRAB_DIR=<폴더> ctest -R LoginGrab` — offscreen 은 글꼴 폴더를 주지 않으면 한글이 네모로 나온다)
  → `scripts/e2e-compare.ps1 -Board S0 -State "<상태 보기 이름>"` · `-Board S1 -State "조작 잠금"`

## 2. 요소 대조표(after 기준)
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| 테마 | 오른쪽 위 다크 · 라이트 | 있음 | 위 14 · 오른쪽 16(떠 있음) | 아이콘 2개 세그먼트 | 툴팁 "다크 테마" · "라이트 테마" | ln2 테두리 · 켬 acb | 켬 = 바탕 | — | 같음 | before 는 레이아웃 안에 있어 카드 위치를 밀었다 → 떠 있게 고침 |
| 카드 | 바탕 가운데 카드 | 있음 | 위 48 · 아래 88 여백 안 가운데 | 400 · 안쪽 32 · 간격 16 · 모서리 12 · 그림자 | — | pn · ln · sh | — | — | 같음 | before 는 위로 치우침(1:2 늘임) · [로그인] 이 카드 아래 여백을 6px 먹음 → 고침(아래 6절) |
| 로고 | 앱 이름 | 있음 | 같음 | 28 사각 · 17 굵게 | "Open NVR"(제품 이름 상수) | ac | — | — | 다름(허용) | 캔버스 "NVR Client" 는 자리표시 — 제품 이름은 common/product.h |
| S0-01 | 서버 선택 + 이중화 노드 | 있음 | 같음 | 칸 36 | 라벨 "서버" · 주소 앞부터 보임 · "● Active NODE-A · ● Standby NODE-B" | okt · ac 점 | ● + 역할 글자 | "서버와 이중화"(캔버스 글 그대로 — 검토 뒤 빠졌던 "재개가 거부되면 지금 화면 위에 재인증 카드만 뜹니다(레이아웃 유지)." 문장을 넣음) | 같음 | 캔버스는 표시 이름 · "연결 가능" — 클라이언트는 주소 · 노드 ID(최근 서버는 주소로 기억). 남긴 차이 5절 |
| S0-02 | 사용자 ID · 비밀번호 | 있음 | 같음 | 칸 36 | 라벨 · 비밀번호 점 • | tx2 라벨 · ln3 테두리 | 실패 때 칸 테두리 rec · "⇪ Caps Lock"(실제로 켜졌을 때만) | "계정 보안"(캔버스 글, 규칙 문구만 R8.5) | 다름(허용) | before 는 비밀번호 점이 ● 로 컸다 → `lineedit-password-character` 로 •. 캔버스 실패 보기는 "⇪ Caps Lock" 이 늘 보이지만 클라이언트는 Caps Lock 상태를 따른다(after 이미지에 없음 — 5절) |
| S0-03 | 실패 · 잠김 안내 | 있음 | 비밀번호 칸 아래 | 띠 높이 글에 맞춤 | "✕ 비밀번호가 맞지 않습니다 (3/5)" · 띠 "✕ 계정 잠김 · 14:42 에 풀림 · 남은 9:12" | rect · bb/bl | ✕ + 글 | 띠 오른쪽 "S0-03 계정 잠김" | 같음 | 잠긴 동안 비밀번호 칸 · [로그인] 끔 + 툴팁(풀리는 시각) |
| S0-04 | 로그인 후 | 화면 밖 | — | — | — | — | — | — | 해당 없음 | AppController(공용) |
| S0-05 | 비밀번호 변경 단계 | 있음(새로) | 같음 | 칸 36 · 버튼 1:2 | "비밀번호 변경" · 사용자 줄 · 새 비밀번호 · 확인 · 규칙 줄 "✓ 9자 이상"(64자를 넘을 때만 "✕ 64자 이하") · [취소] [변경하고 계속] | okt ✓ · rect ✕ · tx3 · | ✓/✕/· + 글 | "S0-05 비밀번호 변경" | 다름(허용 2가지) | 사용자 줄은 제품이 만든다(`changeNote`): 만료 = `GET /me` 의 `password_changed_us` 로 "kim.operator · 마지막 변경 94일 전"(캔버스 글), 서버가 그 시각을 주지 않으면 "마지막 변경 90일 넘음", 임시 비밀번호 = "임시 비밀번호 · 바꿔야 들어갈 수 있습니다". 비교 이미지도 이 함수로 만든 글. [취소] 툴팁은 강제면 "로그인 화면으로 돌아갑니다(이 세션은 끝납니다)", 만료 알림이면 "이번에는 바꾸지 않고 계속합니다(다음 로그인 때 다시 묻습니다)". 차이 ① 규칙 둘째 줄 글(R8.5) ② [변경하고 계속] 켜짐/꺼짐 — 5절 |
| S0-06 | 화면 잠금 | 있음 | 같음 | 같음 | 자물쇠 · "화면 잠김" · "kim.operator · 14:02 부터" · 비밀번호 · [잠금 해제] · [다른 계정으로 로그인] → "▲ 지금 세션을 끝낼까요?" [취소] [로그아웃] | wb/wl 띠 · evt | ▲ + 글 | "S0-06 화면 잠금"(캔버스 글) | 같음 | before 는 자물쇠 아이콘 이름이 없어(lock.svg) 빠져 있었다 → lock-simple. 확인 띠가 열린 채 로그인 중 · 서버 전환 중이 되면 [취소] · [로그아웃] 도 끈다(검토 뒤 고침 — S1-18 띠의 [다른 계정으로 로그인] · [취소] · [로그아웃] 도 같게) |
| S1-18 | 조작 잠금 덮개 | 있음 | AppBar 바로 아래 띠 | 최소 32 · 비밀번호 180 | 자물쇠 · "조작 잠김" · "관제석 <PC 이름> · 14:02 부터" · ? · [잠금 해제] → 비밀번호 · [취소] · [해제] | acb 바탕 · ac 아래 선 · act 글 | — | "S1-18 조작 잠금"(캔버스 글) | 같음 | before 는 처음부터 비밀번호 · [잠금 해제] · [다른 사용자로 로그인] 이 다 펼쳐져 있었다 → 캔버스 openUnlock 단계로. [다른 계정으로 로그인] 은 열린 단계 끝에(캔버스에 없음 — 4절) |
| S0-status | 진행 줄 | 있음 | 카드 아래 | — | "로그인 중…" · "비밀번호 확인 중…" · "비밀번호 바꾸는 중…" · "서버 전환 중… 다른 노드에 연결하고 있습니다" | tx3 | 글 | — | 같음(캔버스에 없음 — 상태 6종) | |

## 3. DCLogic 핸들러 대조(동작 명세)
| 보드 | 핸들러 | 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|
| Login | `setDark` · `setLight` | theme = dark · light | `loginTheme` 의 두 QToolButton → ThemeManager · 켬 표시 | 됨 | LoginTest.ThemeButtonsSwitchTheme |
| Login | `switchStart` | ask = true | `S0-06-switch` → `S0-06-confirm` 보임 · 버튼 숨김 | 됨 | LockTest.SignInAsAnotherUser |
| Login | `switchCancel` | ask = false | `S0-06-cancel` → 확인 띠 숨김 · [다른 계정으로 로그인] 다시 보임 · 세션 그대로 | 됨 | LockTest.SignInAsAnotherUser(둘 다 확인) · LoginTest.SwitchingAlsoBlocksEndSessionConfirm |
| Login | `toSignin`(S0-06 [로그아웃]) | mode = idle | `S0-06-logout` → 로그아웃 → 로그인 대화 상자(덮개 위) | 됨 | LockTest.SignInAsAnotherUser |
| Login | `toSignin`(S0-05 [취소]) | mode = idle | `S0-05-cancel` → 강제 변경이면 로그아웃 → 로그인 대화 상자 · 만료 알림이면 덮개만 거둠 | 됨 | LoginTest.PasswordChangeStepFollowsRules(툴팁 두 가지) · LockTest.PasswordChangeKnowsPasswordFromSignInAgainAndShowsReuse(강제) · LockTest.ExpiredPasswordCancelOnlyClosesCoverAndKeepsSession(만료 — 덮개만 거두고 세션 · 로그아웃 요청 없음) |
| Login | (버튼에 핸들러 없음) [로그인] | — | `loginSubmit` · Return → signInRequested(빈 칸이면 "other" 안내) | 됨 | LoginTest.DialogKeepsApiAndReturnSignsIn |
| Login | (핸들러 없음) [변경하고 계속] | — | `S0-05-submit` · Return → `POST /auth/password` → 성공: 로그아웃 + 새 비밀번호로 다시 로그인 · 실패: 입력 유지 + 안내(저장 실패) | 됨 | LockTest.ForcedPasswordChangeCoversWindowAndSignsInAgain |
| Login | (핸들러 없음) [잠금 해제] | — | `S0-06-unlock` · Return → `POST /auth/unlock` | 됨 | LockTest.ScreenLockCoversWindowAndUnlocksOnlyWithPassword |
| Login | `demos[].pick` | 검토용 상태 보기 | 제품에 없음 — 같은 상태를 API(setFailure · setMode · setStatus)로 띄운다 | 해당 없음 | LoginGrab.Board(평소 ctest 에서도 카드 400 · 가운데 · pn/bg 색 · 캔버스 글을 가른다) |
| Login | `setDark` · `setLight` 의 결과 | 두 테마 모양 | 다크 · 라이트 각각 비교 이미지(7절) | 됨 | LoginGrab.Board(두 테마 모두 가름) |
| Main | `openUnlock` | unlock = true | `S1-18-open` → 비밀번호(180) · [취소] · [해제] · 포커스 | 됨 | LockTest.ControlLockKeepsVideoVisibleAndBlocksInput |
| Main | `closeUnlock` | unlock = false | `S1-18-close` → 입력 · 오류(`S1-18-error`) · 진행 줄(`S1-18-status`) 지우고 [잠금 해제] 로 | 됨 | LockTest.ControlLockKeepsVideoVisibleAndBlocksInput(오류가 난 뒤 닫아 셋 다 확인) |
| Main | `doUnlock` | lock = false | `S1-18-unlock` · Return → `POST /auth/unlock` 성공일 때만 풀림 | 됨 | LockTest.ControlLockKeepsVideoVisibleAndBlocksInput |
| (문서) | 의도 `session.controlLock {on:false}` | — | 풀지 않고 openUnlock | 됨 | 같은 시험 |
| (문서) | Ctrl+Alt+L · 의도 `session.lock` | — | 화면 잠금 덮개 + `POST /auth/lock` | 됨 | LockTest.InstallRegistersIntentsAndUsesDefaultAction · LockTest.ScreenLockAlsoLocksServerSession |
| (문서) | S1-18 [다른 계정으로 로그인] | — | 확인 줄 → [취소] 해제 칸으로 · [로그아웃] 로그인 대화 상자 | 됨 | LockTest.ControlLockSwitchAccountAsksFirst |

## 4. 화면 상태 대조표(공통 6종 ↔ S0)
| 상태 | S0 에서의 뜻 · 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 불러오는 중 | 로그인 중 · 비밀번호 확인 중 · 바꾸는 중 — `setStatus(Busy)` | 캔버스에 없음 | 맞음 | 입력 · 버튼 끔 + 카드 아래 줄 |
| 빈 상태 | 최근 서버 없음 — 서버 칸 자리표시 "https://nvr-a:7443, https://nvr-b:7443" · 첫 칸 포커스 | 캔버스에 없음 | 맞음 | |
| 오류 | 로그인 실패 · 계정 잠김 · 인증서 지문 · 연결 실패(`loginState`) | 같음 | 맞음 | img/login/S0-fail-* · S0-locked-* |
| 권한 없음 | S0 권한 "-" — 계정 잠김(로그인 버튼 끔 + 툴팁)이 가장 가깝다 | — | 해당 없음 | |
| 서버 전환 중 | 잠금 · 변경 덮개 위 "서버 전환 중…" · 해제 · 변경 · 세션 끝내기 확인([취소] · [로그아웃]) 막음 — `setStatus(Switching)` · 장애 조치 중 | 캔버스에 없음 | 맞음 | LockTest.ShowsSwitchingWhileFailingOver · LoginTest.SwitchingAlsoBlocksEndSessionConfirm |
| 저장 실패 | 비밀번호 변경 실패(400 weak_password → 규칙 줄 ✕ · 401 옛 비밀번호 틀림 → 그 칸 비움) — 입력 유지 · `loginState=save_failed` | 캔버스에 없음 | 맞음 | |

## 5. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| 로고 | "NVR Client" ↔ "Open NVR" | 제품 이름 상수(common/product.h) — 캔버스는 자리표시 |
| S0-01 | 캔버스 "관제센터 A — nvr-a.site.local" 표시 이름 · "연결 가능" | 클라이언트는 주소 직접 입력 + 최근 주소(client.ini). 노드 도달 여부는 로그인 전에 알 수 없어 역할 · ID 만 보인다 |
| S0-03 | 계정 잠김 때 꺼진 [로그인] 이 회색(캔버스는 주 색 45% 투명) | 공용 QSS 의 `QPushButton[kind=primary]:disabled` — 공용 부품 요청 |
| S0-02 | 캔버스 실패 보기는 "⇪ Caps Lock" 을 늘 보인다 — 클라이언트는 Caps Lock 이 실제로 켜졌을 때만(after 이미지에 없음) | 캔버스는 그 자리를 보여 주는 예시. 켜지지 않았는데 보이면 거짓 경고다(PRD E2E-S0-01 "Caps Lock 켠 채 한 번" 은 켜졌을 때 보이는지를 본다) |
| S0-05 | 캔버스는 "✕ 두 칸이 같지 않음" 인 채로 [변경하고 계속] 이 켜진 보통 주 버튼(aria-disabled · 투명 없음) — 클라이언트는 규칙을 다 맞추기 전 버튼을 끄고(회색) 툴팁으로 이유를 말한다. 모양만이 아니라 동작(누를 수 있음 ↔ 없음)이 다르다 | PRD E2E-S0-04 "미충족이면 [변경] 비활성" 이 정한 동작. 캔버스에는 꺼진 모양이 없다(이전 기록의 "캔버스는 45%" 는 잘못 — 45% 는 S0-03 [로그인] 뿐) |
| S0-05 | 사용자 줄의 "N일 전" 은 서버가 마지막 변경 시각을 줄 때만 | 로그인 응답(R12.2)에는 없고 `GET /me` 에 `password_changed_us` 를 기대한다 — 지금 서버는 그 필드를 주지 않아 "마지막 변경 90일 넘음" 으로 보인다. 공용(서버 · PRD) 요청 |
| S0-05 | 현재 비밀번호 칸이 첫 로그인(앱 시작 로그인)에는 보인다 | 서버가 `old_password` 를 요구하는데 첫 로그인 비밀번호는 AppController · SessionManager(공용)만 안다. [다른 계정으로 로그인] 으로 들어온 경우는 캔버스처럼 칸이 없다 — 공용 요청: SessionManager 에 비밀번호 변경(또는 로그인 비밀번호 전달) 길 |
| S0-05 | 규칙 둘째 줄 글 | PRD R8.5(대 · 소 · 숫자 · 특수 각 1) — 캔버스 "3종" 은 옛 규칙. 설계 문서 540행도 "S0-05 6규칙 체크 목록" 을 다음 캔버스 판으로 미뤄 둠 |
| S0-05 | 만료(password_expired)만이고 강제가 아니면 [취소] 가 로그인으로 가지 않고 덮개만 거둔다 | 서버가 막지 않는 세션을 끊을 이유가 없다(PRD R8.5 변경 주기) |
| S1-18 | [다른 계정으로 로그인] 이 열린 단계 끝에 있다 | 설계 문서 공통 규칙(덮개는 어느 쪽이든 다른 계정 길) — 캔버스 띠에는 없음 |
| S1-18 | 잠긴 동안 S1 조작 줄 흐림(opacity 0.45) | 주 창 · 라이브 화면(공용) 쪽 표시 — 덮개는 투명하게 입력만 막는다 |
| E2E | S0-05 헤디드 시나리오 없음 | 데모 서버에 비밀번호 변경이 필요한 계정이 없고(e2e.ps1 변수는 admin 하나), admin 비밀번호를 바꾸면 다음 실행이 깨진다 — 공용 요청: e2e 변수에 임시 계정 |

## 6. 고친 것(before → after)
- 카드 아래 여백: 키트 주 버튼은 높이 28 고정(최대 28)인데 QSS 로 최소 40 을 주어 레이아웃 칸(28)과 그린 버튼(40)이 어긋났다 → [로그인] 이 카드 아래 여백 32 중 6px 를 먹었다(before 이미지는 grab 시점 레이아웃까지 겹쳐 더 잘려 보임). 큰 버튼 위젯 높이를 40 으로 고정.
- 안내 줄 줄바꿈은 QLabel wordWrap(heightForWidth) 대신 카드 너비(336)로 직접 나눈다 — 긴 서버 문장도 카드가 따라 커진다(시험).
- 카드 세로 위치(캔버스 위 48 · 아래 88 여백 가운데) · 테마 버튼을 레이아웃 밖으로.
- S0-05 단계 새로(LoginScreen Mode::Change · LockManager "S0-change" 덮개 · 서버 `must_change_password`/`password_expired`).
- S1-18 닫힘/열림 단계(openUnlock · closeUnlock · doUnlock), 자물쇠 아이콘, 도움말 제목 · 본문을 캔버스 글로.
- 화면 잠금 때 `POST /auth/lock`(PRD R8.6).
- 시험 흔들림: 창 노출 · 활성 대기 상한 30초, 활동 신호 시험은 30초 경과를 재서 가른다.
- 검토 뒤(2차): "서버와 이중화" 도움말에 빠진 문장, S0-05 첫 규칙 줄 "9자 이상"(64자 넘을 때만 "64자 이하"), 사용자 줄을 제품이 만들게(`changeNote` · `GET /me`), [취소] 툴팁을 강제 · 만료에 따라, 서버 전환 중 · 로그인 중에 확인 띠 [취소] · [로그아웃] 끔(S1-18 띠도), 비교 이미지에 라이트 테마, grab 은 제품처럼 첫 칸에 포커스(테마 버튼 포커스 테두리 없앰).
- 시험 보강: 만료 [취소] 경로(LockTest.ExpiredPasswordCancelOnlyClosesCoverAndKeepsSession), switchCancel 뒤 [다른 계정으로 로그인] 다시 보임, closeUnlock 이 오류 · 진행 줄을 거둠, LoginGrab.Board 가 그림만 남기지 않고 카드 크기 · 자리 · 색 토큰 · 캔버스 글을 가름(평소 ctest 에서도 돈다).

## 7. 전후 이미지(왼쪽 캔버스 · 오른쪽 클라이언트)
다크(`*-after.png`)와 라이트(`*-light-after.png` — 캔버스 `-State '{"theme":"light","@view":"<상태 보기>"}'`) 두 벌. before 는 다크만.
- img/login/S0-fail-before.png · S0-fail-after.png · S0-fail-light-after.png — 로그인 실패
- img/login/S0-locked-before.png · S0-locked-after.png · S0-locked-light-after.png — 계정 잠김(S0-03 띠 bb/bl)
- img/login/S0-screen-before.png · S0-screen-after.png · S0-screen-light-after.png — 화면 잠금
- img/login/S0-change-after.png · S0-change-light-after.png — 비밀번호 변경(before 는 단계가 없었다)
- img/login/S1-18-closed-before.png · S1-18-closed-after.png · S1-18-closed-light-after.png — 조작 잠금(닫힘, 띠 acb · act)
- img/login/S1-18-open-after.png — 조작 잠금(해제 칸 열림, 캔버스는 닫힘 상태)
- 라이트에서도 S0-01 노드 줄(okt · ac 점) · S0-03 띠 · S1-18 띠 색이 캔버스와 같다. 남은 차이는 5절 그대로(로고 이름 · 서버 표시 · [로그인]/[변경하고 계속] 꺼진 모양 · Caps Lock · 규칙 둘째 줄).
