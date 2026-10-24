# 결정 기록 — c3 S0 로그인 · 화면 잠금 · 조작 잠금 덮개

## 1. 401 남은 횟수 · 423 잠김 시각을 대화 상자에 어떻게 넘기나
- options: (a) 대화 상자가 직접 로그인 요청을 보내 응답 본문을 읽는다 (b) main.cpp 가 넘기는 오류 문장(setError)을 그대로 보이고, 구조화된 판정(classifyLoginFailure)과 `LoginDialog::setFailure` 를 더해 두어 기반이 본문을 넘기면 바로 쓰게 한다 (c) 서버 문장을 글자로 맞춰 본다
- chosen: (b)
- why: main.cpp · net 은 이 카드가 고칠 수 없다. (a) 는 로그인을 두 번 해 세션 · 감사가 겹친다. (c) 는 문장이 바뀌면 깨진다. 지금 서버는 401 `unauthorized`(remaining 없음) · 잠김은 403 `forbidden` 이라 어차피 남은 횟수 · 시각이 오지 않는다.
- effect: 지금 실패하면 "✕ 로그인하지 못했다: <서버 문장>" 이 S0-03 자리에 뜬다(횟수 · 남은 시간 없음). 고치려면 — **서버 필요**: `POST /api/v1/auth/login` 실패 401 `{error:{code:"bad_credentials", remaining}}` · 423 `{error:{code:"locked", locked_until}}`(UTC μs 또는 ISO). **기반 필요**: `net::ApiError` 에 응답 본문(또는 remaining · locked_until)을 싣고, `app/main.cpp` 의 `ask()` 가 `dialog.setError(...)` 대신 `dialog.setFailure(screens::login::classifyLoginFailure(e.http_status, body, e.message))` 를 부른다(한 줄).

## 2. 비밀번호 변경 단계의 "현재 비밀번호"
- options: (a) 변경 카드에 현재 비밀번호 칸을 더한다 (b) 로그인 대화 상자가 받은 비밀번호를 메모리에서 변경 단계로 넘긴다
- chosen: (b) — `stashLoginPassword` / `takeLoginPassword`(꺼내면 지움, 디스크에 쓰지 않음)
- why: 캔버스의 변경 카드에는 새 비밀번호 두 칸뿐이고, 서버 `POST /api/v1/auth/password` 는 `old_password` 를 받는다. 방금 로그인에 쓴 비밀번호가 곧 현재 비밀번호다.
- effect: 로그인할 때마다 꺼내 지운다(변경 단계면 그 단계 동안만 LockManager 가 들고 있다). 칸을 더하려면 LoginScreen::buildChange 에 칸 하나.

## 3. 변경 뒤 세션 자격 증명
- options: (a) 변경만 하고 그대로 둔다 (b) 같은 노드에 새 비밀번호로 다시 로그인한다
- chosen: (b)
- why: SessionManager 는 장애 조치 재로그인에 쓸 비밀번호를 기억하는데 바꿀 공개 함수가 없다. 그대로 두면 다음 장애 조치에서 401 → 로그아웃된다.
- effect: 변경하면 로그인이 한 번 더 일어난다(loggedIn 이 다시 나와 AppController 가 카메라 · 상태를 다시 받는다). **기반 필요(선택)**: `SessionManager::updatePassword(QString)` 같은 것이 생기면 다시 로그인하지 않아도 된다.

## 4. 해제 엔드포인트가 서버에 없을 때(지금)
- options: (a) 해제를 로그인으로 대신한다 (b) "서버 준비 중" 을 보이고 [다른 계정으로 로그인] · [다시 로그인] 으로만 빠져나가게 한다
- chosen: (b)
- why: 공통 규약 — 서버에 없는 기능은 실제 호출 결과(404 · 405 · 501)로 ServerPending 을 보이고 다른 길로 흉내 내지 않는다. 대신 갇히지 않게 세션을 끝내고 다시 로그인하는 길은 늘 둔다.
- effect: 지금 서버로는 잠그면 다시 로그인해야 풀린다. **서버 필요**: `POST /api/v1/auth/unlock {password}` → 200 · 틀리면 403(또는 401 bad_credentials remaining — 401 은 SessionManager 가 조용히 재로그인 후 한 번 다시 보내므로 403 이 낫다) · 잠김 423 `locked_until`. 잠금 · 해제 감사도 서버가 남긴다(잠금 알림 엔드포인트는 계약에 없어 부르지 않는다).

## 5. 잠금 방식 · 유휴 시간을 어디서 읽나
- options: (a) 서버 정책(S12-05)을 받는다 (b) client.ini `lock/mode`(screen | console) · `lock/idle_minutes`(기본 30, 0 = 안 함)
- chosen: (b)
- why: 설계상 "관제석별 덮어쓰기" 라 PC 마다의 값이 필요하고, 서버에 정책 엔드포인트가 아직 없다. 설정 화면(S12)은 다른 카드다.
- effect: 기본 = 화면 잠금 · 30분. 설정 화면 카드가 같은 키를 쓰면 된다(`screens/login/login_rules.h` 의 lockMode · idleLockMinutes).

## 6. 조작 잠금 동안 무엇을 막나 · 어떻게
- options: (a) 각 화면(그리드 · PTZ · 재생)에 잠금 상태를 알려 각자 막게 한다 (b) 앱 전체 이벤트 필터로 덮개 밖 위젯의 입력(키 · 단축키 · 마우스 누름 · 휠 · 끌어 놓기 · 터치)을 버린다
- chosen: (b)
- why: 다른 카드의 화면을 고치지 않고 한 곳에서 빠짐없이 막는다. 그리기 · 영상 · 소리는 입력이 아니라 그대로 돈다(분리 창 · 다른 모니터 창도 막힌다).
- effect: 캔버스의 "잠긴 동안 트리 · 도구줄 · 탭 흐리게" 와 타일 T13(자물쇠 표시)은 하지 않았다 — 그 위젯을 가진 카드가 `lockManager`(objectName, ScreenHost 의 자식)의 `lockChanged` 를 받아 칠하면 된다. 마우스 올림 · 툴팁은 막지 않는다.

## 7. 화면 잠금이 가리는 범위
- options: (a) 주 창만 덮는다 (b) 분리 창 · 모니터 창도 모두 덮는다
- chosen: (a) + 입력은 모든 창에서 막음
- why: 덮개 부모는 ScreenHost::overlayParent()(주 창) 하나다. 다른 창 목록은 WindowManager 쪽이고, 창마다 덮개를 올리는 기반이 없다.
- effect: 화면 잠금 중에도 분리 창의 영상은 보인다(조작은 막힘). 필요하면 WindowManager 가 창 목록을 주는 대로 같은 LoginScreen 을 덮으면 된다.

## 8. 앞선 시나리오가 쓰는 objectName
- options: (a) 입력 칸 이름을 요소 ID 로 바꾼다 (b) 구역은 요소 ID(S0-01 · S0-02 · S0-03 · S0-05 · S0-06), 칸은 loginServers · loginUser · loginPassword 그대로, 로그인 버튼 loginSubmit
- chosen: (b)
- why: s1-smoke 와 README 가 loginUser · loginPassword 를 쓰고 이 카드는 그 파일을 고칠 수 없다.
- effect: 세부 요소는 "S0-0n-…" 이름(S0-02-caps · S0-05-new · S0-06-unlock …).

## 9. 잠금 아이콘
- options: (a) res/icons/lock.svg 를 더한다 (b) ui::iconPixmap("lock") 을 쓰되 파일은 더하지 않는다
- chosen: (b)
- why: 이 카드의 쓰기 범위에 res/icons 가 없다(하네스가 막음).
- effect: 지금은 자물쇠 자리가 비어 있다. **기반 필요**: `apps/nvr-client/res/icons/lock.svg`(Phosphor Regular "lock" 원본)를 더하면 코드 변경 없이 보인다.

## 10. Caps Lock 판정
- options: (a) 플랫폼 API (b) 입력한 글자와 Shift 로 짐작 (c) 둘 다
- chosen: (c) — Windows 는 GetKeyState(VK_CAPITAL), 그 밖은 영문자 대소문자와 Shift 가 어긋나는지로 짐작
- why: Qt 에 공통 API 가 없다. 파일 이름 끝(_win · _linux)으로 플랫폼을 가르는 저장소 관례를 따랐다.
- effect: Linux 에서는 첫 영문자를 칠 때 표시가 뜬다.

## 11. "다른 계정으로 로그인" · 변경 취소 뒤 로그인 대화 상자를 닫으면
- options: (a) 앱을 끝낸다 (b) 잠금 화면으로 돌아간다
- chosen: (a)
- why: 이미 세션을 끝냈으므로 돌아갈 잠금이 없다. main.cpp 의 처음 로그인 대화 상자도 취소하면 앱을 끝낸다.
- effect: LockManager::signInAgain 의 rejected 연결 한 줄.

## 12. 덮개를 거두는 시점(다른 계정으로 로그인)
- options: (a) 대화 상자를 받은 즉시 거두고 로그인한다 (b) 로그인이 성공한 뒤 거둔다
- chosen: (a)
- why: 로그인이 실패하면 main.cpp 가 주 창을 부모로 자기 대화 상자를 띄우는데, 덮개가 남아 있으면 그 입력까지 막힌다.
- effect: 새 로그인을 기다리는 몇 초 동안 주 창(이전 화면 구성)이 보인다. 세션을 끝낼 때 화면 구성 · 열린 재생 · 내보내기를 닫는 일은 **기반 필요**(AppController 가 logout 에 반응).
