# 결정 기록 — c1 S0 로그인 · 화면 잠금 · 조작 잠금 덮개(S1-18)

## 1. 잠금 해제 재인증을 어떻게 확인하나
- options: (a) 세션 REST(ctx.rest)로 `POST /api/v1/auth/unlock` (b) 같은 엔드포인트를 이 모듈 전용 RestClient(주소 · 토큰만 세션에서 빌림)로 (c) 같은 자격 증명으로 다시 로그인해 본다
- chosen: (b)
- why: 서버는 틀린 비밀번호에 401 `invalid_credentials{remaining}` 을 준다. 세션 REST 는 401 이면 조용히 재로그인한 뒤 같은 요청을 한 번 더 보내므로 틀린 비밀번호 한 번이 재로그인 + 실패 두 번(계정 잠김 카운트 2)이 된다. (c) 는 새 세션을 만들고 감사가 겹친다. 서버 `/auth/unlock` 은 잠기지 않은 세션에도 비밀번호를 확인하고 실패 횟수 · 감사(`session.unlock`)를 남긴다. (pattern: reuse · follow-recommended)
- effect: 틀리면 "✕ 비밀번호가 맞지 않습니다 (n/5)", 5회째 "계정 잠김 · HH:mm 에 풀림". 404 · 405 · 501 이면 "서버 준비 중". 바꾸려면 `LockManager::requestUnlock` 한 곳.

## 2. 잠글 때 서버에도 잠금(`POST /api/v1/auth/lock`)을 거나
- options: (a) 건다(서버 세션 잠김 → 감사 `session.lock`) (b) 클라이언트 덮개만, 해제만 서버 확인
- chosen: (b)
- why: 서버 `/auth/lock` 은 세션의 정책 방식(lock_mode, 기본 screen)으로 잠근다. screen 이면 GET 까지 423 이라 레이아웃 동기화 · 상태 폴링 · SSE 다시 붙기 · Media 가 모두 거절되고, SSE 가 다시 붙지 못하면 세션이 장애 조치로 빠질 수 있다. 조작 잠금을 operation 으로 걸 길(방식 인자)도 없다. 앞 시도들이 부하 · 흔들림으로 되돌려진 점을 생각해 실서버 흐름을 흔들지 않는 쪽을 골랐다. (pattern: follow-recommended)
- effect: 해제는 서버 감사에 남지만 잠금(수동 · 클라이언트 유휴)은 서버 감사에 남지 않는다. **서버 필요(선택)**: `/auth/lock` 이 `{mode:"screen"|"operation", record_only:true}` 처럼 차단 없이 감사만 남기는 길을 주면 `LockManager::setOverlay` 에서 한 줄로 부른다.

## 3. 유휴 시간 · 유휴 잠금 방식은 어디서 오나
- options: (a) client.ini 만 (b) 서버 정책(로그인 응답 `session.idle_s` · `session.lock_mode`)만 (c) client.ini `lock/idle_minutes` 덮어쓰기 → 서버 `session.idle_s` → 30분, 방식은 서버 `lock_mode`
- chosen: (c). 시험은 `LockManager::setIdleIntervalMs` 로 짧게 넣는다(넣은 값이 가장 앞선다).
- why: 설계 S12-05 "잠금 방식 · 유휴 잠금은 정책, 관제석별 덮어쓰기". 서버는 이미 `idle_s` 동안 쓰기가 없으면 세션을 잠근다 — 클라이언트가 같은 값으로 잠가야 서버만 잠겨 요청이 423 이 되는 일이 줄어든다. (pattern: broad)
- effect: 유휴 → lock_mode `operation` 이면 조작 잠금(S1-18), 그 밖은 화면 잠금. app.lock · `session.lock` 은 목표대로 늘 화면 잠금.

## 4. 서버 유휴 잠금과 맞추는 활동 신호
- options: (a) 보내지 않는다 (b) 사람 입력이 있을 때 `POST /api/v1/auth/activity` 를 30초에 한 번까지
- chosen: (b)
- why: 서버는 쓰기 요청 · `/auth/activity` 만 유휴를 다시 센다(GET · SSE 는 세지 않음). 보내지 않으면 사람이 화면을 보고 누르기만 하는 동안에도 서버가 10분 뒤 세션을 잠가 모든 요청이 423 이 된다. 유휴 잠금과 이어진 일이라 함께 했다. (pattern: broad)
- effect: 입력 중에는 30초마다 많아야 한 번 요청. 끄려면 `LockManager::reportActivity` 를 지운다.

## 5. 로그인 대화 상자의 '로그인 중' · 실패 종류를 어떻게 보이나(main.cpp 는 이 카드가 고칠 수 없다)
- options: (a) 대화 상자가 직접 로그인한다(main.cpp 흐름 변경 필요) (b) AppController::start 가 같은 S0 대화 상자를 '로그인 중'(입력 막음)으로 띄우고 로그인이 끝나면 닫는다. 실패 코드는 AppController 가 `LoginDialog::rememberFailure` 로 맡겨 두고, main.cpp 가 다시 연 대화 상자의 `setError(문장)` 이 그 문장을 담은 실패면 코드로 틀림 · 잠김 · 지문을 가린다
- chosen: (b)
- why: 목표가 "app_controller 는 로그인 대화 상자를 띄우는 부분만 최소로" 라고 했고, main.cpp · net 은 쓰기 범위 밖이다. 대화 상자의 공개 API(setServers · setUser · setError · servers · user · password · splitServers · confirmServerFingerprint)는 그대로다.
- effect: 로그인 중 대화 상자 objectName `loginProgress`(주 창 활성을 빼앗지 않음). **기반 필요**: 로그인 실패의 남은 횟수 · 풀리는 시각은 `net::ApiError` 가 응답 본문을 싣지 않아 로그인 화면에는 보이지 않는다(횟수 없이 "✕ 비밀번호가 맞지 않습니다", "잠시 뒤 다시 시도하세요"). `ApiError` 에 `details` 를 더하고 `SessionManager::loginFailed` 가 넘기면 `LoginDialog::rememberFailure` 에서 `classifyFailure(…, body)` 로 바로 쓴다. 잠금 해제(1)는 본문을 직접 읽으므로 횟수 · 시각이 보인다.

## 6. '서버 전환 중' 상태를 언제 보이나
- options: (a) 로그인 중 다음 노드로 넘어갈 때 (b) 잠긴 동안 세션이 장애 조치(Reconnecting)일 때 + 대화 상자 API(`setStatus(Switching)`)
- chosen: (b)
- why: SessionManager 는 처음 로그인 중 후보 노드를 바꿀 때 신호를 내지 않는다(net 은 범위 밖). 설계상 장애 조치 때는 로그인 화면으로 오지 않으므로, 그 상태가 실제로 보이는 곳은 잠금 덮개(해제를 확인할 서버가 없는 동안)다.
- effect: 잠금 화면 · 조작 잠금 띠에 "서버 전환 중…" + 해제 버튼 끔. **기반 필요(선택)**: 로그인 후보를 바꿀 때 신호(`SessionManager::tryingNode(url)`)가 생기면 AppController 의 로그인 중 대화 상자에 `setStatus(Switching)` 한 줄.

## 7. 조작 잠금 덮개의 모양 · 막는 방법
- options: (a) AppBar 아래 띠만 올리고 입력은 앱 이벤트 필터로만 막는다(앞 시도) (b) 주 창 전체를 덮는 투명 덮개(누름 · 휠 · 끌어 놓기는 덮개가 받음) + 띠 + 앱 이벤트 필터(키 · 단축키 · 분리 창)
- chosen: (b)
- why: 목표 "영상은 보이고 조작만 막는 덮개를 overlayParent 위에". 투명 덮개라 눌리는 자리가 늘 덮개라서 시험에서 `childAt` 으로 확인할 수 있다. 다른 화면 카드의 코드를 고치지 않는다.
- effect: 타일 T13 표시 · 도구줄 흐림은 하지 않았다 — 타일 카드가 `lockManager`(objectName, ScreenHost 의 자식) 의 `lockChanged` 를 받아 칠하면 된다. 분리 창은 덮지 않고 입력만 막는다.

## 8. `session.controlLock {on:false}` 의 뜻
- options: (a) 바로 푼다 (b) 풀지 않고 해제 칸으로 포커스만
- chosen: (b)
- why: 목표 "해제는 재인증으로 한다". 의도는 아무 화면이나 부를 수 있으므로 재인증을 건너뛰는 길이 되면 안 된다.
- effect: 풀려면 비밀번호를 넣어야 한다.

## 9. 로그인 대화 상자에서 뺀 것 — 비밀번호 변경 단계(S0-05)
- options: (a) 앞 시도처럼 S0-05 를 함께 만든다 (b) 이번 목표 목록에 없으므로 뺀다
- chosen: (b)
- why: 목표는 서버 목록 · 주소 · 사용자 · 비밀번호 · 상태 · 지문 경고 · 잠금 · 덮개만 적었다("범위를 넓히지 않는다").
- effect: must_change_password 세션은 지금처럼 서버가 403 password_change_required 로 막는다. 나중에 `LoginScreen` 에 단계 하나를 더하면 된다.

## 10. 다른 계정으로 로그인 뒤 대화 상자를 닫으면
- options: (a) 앱을 끝낸다 (b) 잠금으로 돌아간다
- chosen: (a)
- why: 이미 세션을 끝냈으므로 돌아갈 잠금이 없다. main.cpp 의 처음 대화 상자도 취소하면 앱을 끝낸다.
- effect: `LockManager::signInAgain` 의 rejected 연결 한 줄. 덮개는 로그인 요청 직전에 거둔다(실패하면 main.cpp 가 주 창 위에 띄우는 대화 상자 입력을 덮개가 막지 않게).

## 12. 되돌려진 앞 구현(0ef2fdf · 50ad04f)을 어디까지 그대로 옮기나(작업 중 더해진 사용자 지시)
- options: (a) 앞 구현 파일을 그대로 되살린다(`git show 50ad04f:<경로>`) (b) 앞 구현을 출발점으로 옮겨 쓰되 지금 main · 이번 목표와 맞지 않는 부분만 새로 쓴다 (c) 처음부터 다시 짠다
- chosen: (b) — 이미 이 방식으로 만들었다. 그대로 옮긴 것: LoginScreen 의 카드 · 테마 전환 · S0-01/02/03 · S0-06 구성, Caps Lock 판정(caps_lock_win/linux), 최근 서버 · knownNodes, LockManager 의 앱 이벤트 필터(ShortcutOverride 고침 포함) · 해제 흐름 · 다른 계정으로 로그인 · 덮개 배치. 새로 쓴 것: 의도 이름(`lock.screen`/`lock.console` → `session.lock`/`session.controlLock{on}`), 덮개 이름(`S0` → `S0-lock`, 띠 → 투명 덮개 `S1-18` + `S1-18-bar`), app.lock 은 새로 add 하지 않고 기본 동작에 연결(지금 registerDefaults 에 있음 — 앞 구현처럼 add 하면 같은 id 두 번), 실패 판정을 지금 서버 형식(`invalid_credentials`·`account_locked`, details.remaining·locked_until_us)으로, 해제를 전용 RestClient 로(DECISIONS 1), TLS 지문 경고 · confirmServerFingerprint(앞 구현 뒤에 main 에 들어온 TLS), 로그인 중 · 서버 전환 중 상태, 유휴 정책(서버 idle_s · lock_mode). 뺀 것: 비밀번호 변경 단계(DECISIONS 9), ScreenState 서버 준비 중 틀(문장으로 대신).
- why: 사용자 지시 "처음부터 다시 짜지 말고 옮겨 쓰고, 맞지 않는 부분만 새로 쓴다". (a) 는 지금 main 과 맞지 않는다(의도 이름 · app.lock 중복 등록 · 지금 서버의 오류 코드 · TLS). (pattern: reuse)
- effect: 되돌려진 원인이던 시험은 모두 조건 대기(`waitUntil`, 상한 30초) · 가짜 서버 빈 포트(`FakeHttpServer::listen()` = 포트 0)로 다시 썼다 — 앞 시험의 `waitFor(…, 3000)` 같은 짧은 상한과 고정 대기가 없다. 8개 프로세스 동시 실행 × 3회로 흔들림 없음을 확인(PLAN 검증 기록).

## 11. 잠금 아이콘
- options: (a) res/icons/lock.svg 를 더한다 (b) `ui::iconPixmap("lock")` 을 쓰되 파일은 더하지 않는다
- chosen: (b)
- why: res/** 는 이 카드의 쓰기 범위 밖이다.
- effect: 지금은 자물쇠 자리가 비어 보이지 않는다. **기반 필요**: `apps/nvr-client/res/icons/lock.svg`(Phosphor Regular "lock")를 더하면 코드 변경 없이 보인다.
