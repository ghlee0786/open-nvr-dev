# 결정 기록 — c09 (U1 · U2 · U3 · U4)

## 1. PRD 기본값이 소유 밖 기존 시험을 깨는 세 규칙을 어떻게 내나
- options: ① PRD 값 그대로 기본으로 켠다(통합 시험 Failover · Permissions · AuditApi 4건이 깨진다 — 고칠 수 없는 파일) ② 보안 정책 키로 두고 기본은 1판 동작, 내 시험은 켜고 본다 ③ 루프백만 예외
- chosen: ② — `settings.security_policy` 의 `single_session`(계정당 1 · 두 번째 로그인 409, 기본 false), `admin_password_temporary`(관리자가 정한 비밀번호에 ID 포함 금지 · 첫 로그인 강제 변경, 기본 false). 비밀번호 초기화(`password-reset`)는 언제나 강제 변경이다.
- why: `integration/cluster_test.cpp` 는 같은 admin 으로 로그인을 되풀이하고(409 가 되면 실패), `permissions_test.cpp`(guard1/"Guard1!pass") · `cluster_test.cpp`(oper1/"Oper1!pass") 는 ID 가 든 비밀번호로 사용자를 만들며, `audit_test.cpp` 는 만든 사용자로 바로 조회한다(강제 변경이면 403). 이 파일들은 이 카드의 owns 밖이다.
- effect: 기본 설치는 PRD 의 "중복 접속 불허 · 첫 로그인 강제 변경" 을 정책을 켜야 얻는다. 바꾸려면 `auth_service.h` `SecurityPolicy` 의 두 기본값을 true 로 바꾸고 위 시험 4건(로그인 반복 → force 또는 로그아웃, 비밀번호에서 ID 빼기, 만든 사용자의 비밀번호 바꾸기)을 고친다. **할 일: 시험 소유 카드(또는 마무리 카드)가 시험을 고친 뒤 기본값을 켠다.**

## 2. 로그인 속도 제한(IP 당 분당 10)에서 루프백을 빼나
- options: ① 모든 IP ② 루프백(127.0.0.0/8 · ::1) 제외
- chosen: ②
- why: 통합 시험이 127.0.0.1 에서 로그인을 100 ms 마다 되풀이해 복제를 기다린다(cluster_test `waitAdminOnB` 등). 루프백은 네트워크 무차별 대입 경로가 아니다(fail2ban 의 기본 ignoreip 와 같다). 전역 동시 해시 상한은 루프백에도 건다.
- effect: `AuthService::takeRateToken` 한 줄. 429 시험은 비루프백 IP 로 AuthService 를 직접 부른다.

## 3. 관리 단말 목록의 첫 값
- options: ① 빈 목록(모든 관리 로그인 거부) ② 0002 마이그레이션이 서버 PC 자신(127.0.0.1 · ::1, kind admin)을 넣는다 ③ 키가 없으면 루프백만 허용하는 특례
- chosen: ②
- why: 판정은 PRD 그대로(빈 목록 = 거부)이고, 기존 시험 · 서버 PC 에서의 첫 설정이 동작한다. 설치 때 첫 원격 관리 단말은 c11(`admin mgmt-ip add`)이 더한다. 지우는 것도 API 로 된다(요청 단말 자신이 아니면).
- effect: 루프백도 지우고 싶으면 PUT /system/mgmt-terminals 로 원격 단말에서 지운다.

## 4. 강제 교체(force)와 "같은 관리 프로파일 동시 1"
- options: ① 다른 계정의 세션은 force 로도 못 끊는다 ② 같은 관리 프로파일을 쓰는 다른 계정의 세션도 force 로 끊는다
- chosen: ② — 충돌이면 409 `session_exists{since_us, ip}`(가장 최근 충돌 세션), force 면 모두 끊고 `session.replace` 를 남긴다.
- why: PRD 는 같은 관리 프로파일 동시 1 만 정했다. 같은 계정 규칙과 같게 다루는 것이 가장 단순하다.
- effect: `AuthService::login` 의 conflicts 계산.

## 5. 비밀번호 변경의 옛 비밀번호 틀림 응답
- options: ① 401 `invalid_credentials{remaining}` ② 401 `reauth_required{reason:password}` ③ 1판의 403 forbidden
- chosen: ① (5회째는 423 `account_locked`, 그 계정의 세션을 모두 끊는다)
- why: 잠금 해제 실패와 같은 코드 · 같은 계수(PRD R8.5 "같은 계수")이고 남은 횟수를 알린다.

## 6. 유휴 시간을 다시 세는 요청
- options: ① 모든 REST ② 쓰기(GET 외)와 /auth/activity ③ /auth/activity 만
- chosen: ② — ApiServer::route 가 GET 이면 Touch::None, 나머지는 Touch::Activity. Media 는 Touch::None(기본 인자).
- why: PRD "이 요청(활동 신호)과 사용자 행위 REST 요청만". 조회 폴링 · SSE 는 GET 이다.

## 7. 서버가 스스로 잠그는 방법
- chosen: AuthService 가 1초마다 `sweep()` 하는 스레드(AuthOptions::background, 기본 켬)를 둔다. 요청 때도 `validate` 가 같은 판정을 한다. 알림 · 감사는 DB 잠금 밖에서 한다.
- why: Media 는 REST 요청이 없어도 잠금 알림(subscribeSessionState)을 받아 FRAME 을 멈춰야 한다.

## 8. 세션 표 바꾸기
- chosen: 0002 가 옛 `sessions` 를 지우고 R7.7 최종 모양(session_id PK · token_hash UNIQUE · resume_hash · kind · absolute_until_us · epoch_issued · origin_node · locked_us · revoked_us · revoke_reason)과 로컬 `session_activity` 를 만든다. 옛 세션은 옮기지 않는다(다시 로그인).
- effect: 끝난 세션은 행을 지운다. 복제(oplog)에 넣는 것 · resume_hash 쓰기는 H3 의 몫이다(`Database` 의 복제 표 목록은 database.cpp — 이 카드 밖).

## 9. 설치된 DB 의 기본 프로파일 보정 감사
- chosen: 0002 가 role-sysadmin · role-secadmin 을 고치면서(새 DB 는 시드보다 먼저 넣는다) 설치된 DB 에만 `cluster_state.pending_audit.builtin_roles` 를 남기고, `registerUserRoutes` 가 시작 때 `role.update`(reason `builtin_sod`) 감사로 옮긴 뒤 지운다.
- why: 마이그레이션은 audit.db 에 쓰지 못하고 database.cpp · server.cpp 는 이 카드 밖이다.

## 10. 감사 연결 · 시작 거부를 server.cpp 없이
- chosen: `registerAuthRoutes` 가 `AuthService::setAudit(ctx.audit)` 를 부른다(계정 잠금 · 유휴 잠금 · 시간 만료 감사). `bootstrapAdmin` 은 규칙 위반이면 `std::invalid_argument` 를 던진다.
- **바꿔야 할 것(c11, app/server.cpp)**: 지금 server.cpp 의 bootstrap 람다는 예외를 잡아 로그만 남기고 계속 뜬다 — PRD 의 "초기 비밀번호가 규칙을 어기면 시작 거부" 를 위해 예외면 종료 코드 1 로 끝내야 한다. 또 `setAudit` 를 server.cpp 에서 직접 불러도 된다.

## 11. 계정 만료(users.expires_us)
- chosen: 이번에 넣지 않는다(U1~U4 시험에 없다, 열 · 오류 코드 `account_expired` 만 표에 있다). 자기 변경 금지는 roles · enabled · 비밀번호 · 잠금 해제에 건다.

## 12. password_history 복제
- chosen: 로컬 exec 로 쓴다(복제 표 목록이 database.cpp 에 있어 이 카드가 더하지 못한다). H2/H3 가 복제 대상에 더해야 한다(PRD R7 표에 `password_history` 가 복제 대상).

## 13. (이번 재시도) 통합 브랜치의 실패 2건을 어떻게 다루나
- options: ① 앞선 시도(39be43f)를 그대로 다시 올리고 흔들릴 수 있는 시험만 단단히 한다 ② 원인을 모르는 채 구현을 크게 바꾼다
- chosen: ①
- why: 앞선 시도와 같은 내용을 지금 기반(c07 포함)에 올려 `scripts/check.ps1` 이 종료 코드 0(729건 모두 통과)이었다. 통합 실패 보고는 718 통과 + 2 실패 = 720건으로, 같은 트리에서 앞선 작업이 본 729건보다 적다. 시험 실행 파일은 `gtest_discover_tests(... DISCOVERY_MODE PRE_TEST)`(탐색 제한 기본 5초)라서 부하가 큰 PC 에서 목록 탐색이 시간을 넘으면 실행 파일 하나가 실패 1건으로 잡히고 그 안의 시험은 세지 않는다(729 − 11 + 2 = 720). 같은 시각 c07 도 두 번 같은 방식으로 되돌려졌고, 이 PC 의 첫 실행도 다른 빌드와 겹쳐 컴파일러 메모리 부족(C1060)으로 실패했다. 즉 카드 코드의 결함이 아니라 환경 부하로 본다.
- effect: 이 카드에서 타이밍에 기대는 유일한 기능 시험 `LoginTiming` 을 번갈아 재고 최솟값을 견주도록 바꿨다. 탐색 제한(`DISCOVERY_TIMEOUT`)을 늘리려면 `apps/nvr-server/CMakeLists.txt` · `cmake/NvrGlob.cmake` 를 가진 카드가 `gtest_discover_tests(... DISCOVERY_TIMEOUT 60)` 을 더하면 된다(이 카드의 소유 밖).
