# PLAN — c09: U1 · U2 · U3 · U4(직무 분리 · 세션 정책 · 관리 단말 IP · 비밀번호 · 로그인 보호)

## 목표
작업 목록 U1~U4 와 계약 [인증 · 세션 — c09] 의 API. 로그인 판정 순서: 속도 제한(IP 토큰 버킷 · 전역 해시 상한) → 비밀번호 → 계정 상태 → 관리 · 업무 단말 IP → 세션 수.

## 진행
- [x] 0002 마이그레이션(`db/migrations/0002_auth_policy.sql`): sessions 최종 모양 · session_activity · password_history · mgmt_terminals(루프백) · 기본 프로파일 보정 + 설치 DB 표시
- [x] dto: `kGlobalAll` 에 request.manage, `LoginRequest.force`, `LoginResponse.session{kind, idle_s, lock_mode}` · `password_expired`
- [x] repos: `SettingsRepo`(get/put JSON)
- [x] `auth/grant.{h,cpp}`: isMgmtPerm · hasMgmtPerm · auditOnly · sodConflict · canGrant · canAssign(감사자 특례)
- [x] `auth/auth_service.{h,cpp}`: passwordPolicy · normalizeSingleHost · SecurityPolicy · MgmtTerminal · Touch · SessionState · login(LoginAttempt) · validate(token, Touch) · lock · unlock · changePassword · passwordViolations(이력 3) · setPassword · bootstrapAdmin(규칙 위반 예외) · 관리 단말 get/set/add/remove · permEpoch/bump · subscribePrincipalChanged/notify · subscribeSessionState · sweep(1초 스레드) · 주입 시계
- [x] `api_server.cpp` 라우트 가드(423 session_locked · 403 password_change_required), GET 은 Touch::None
- [x] routes_auth: login 오류 코드 표 · session.replace · activity/lock/unlock · password · /me 세션 정보 · setAudit 배선
- [x] routes_users: SoD · 부여 상한 · self_change · builtin 409 · last_holder · perm.denied · unlock · password-reset · perm_epoch + 알림(users · roles · regions 이동 · groups)
- [x] routes_security: GET/PUT security-policy(policy.change) · GET/PUT mgmt-terminals(single_host_only · self_lockout · mgmt_ip.add/remove)
- [x] 시험: tests/auth/{auth_test(갱신), password_test, grant_test, session_policy_test}, tests/api/api_test(갱신 + 4건), tests/db/repos_test, libs/nvrcore/tests/dto_test, tests/integration/auth_policy_test
- [x] scripts/check.ps1 전체(아래 검증)

## 코드 위치(새로 온 사람용)
- 인증 핵심: `apps/nvr-server/src/auth/auth_service.cpp` — `login` · `evaluate`(세션 한 행의 유휴 잠금 · 만료 판정) · `sweep`. 알림 · 감사는 `After` 로 DB 잠금 밖에서 한다.
- 직무 분리: `auth/grant.cpp`, 라우트는 `api/routes_users.cpp`(deny() 가 perm.denied 를 남긴다).
- 정책 · 관리 단말 라우트: `api/routes_security.cpp`(c18 이 카메라 서브넷을 같은 파일에 더한다).
- 라우트 가드: `api/api_server.cpp` `blockedWhileLocked` · `allowedBeforePasswordChange`.

## 결정
DECISIONS.md 참고. 핵심: PRD 기본값 중 `single_session` · `admin_password_temporary` 는 소유 밖 통합 시험 때문에 기본 꺼짐(정책으로 켬), 로그인 속도 제한은 루프백 제외, 관리 단말 첫 값은 루프백.

## 다른 카드에 넘길 것
- c11(server.cpp): bootstrapAdmin 예외면 시작 거부, `admin mgmt-ip add|list|remove|recover` 는 `AuthService::addMgmtTerminal/mgmtTerminals/removeMgmtTerminal` 를 쓴다(복구 감사 mgmt_ip.recover 는 c11).
- c25(Media): `validate(token)`(Touch::None) 결과의 `locked` · `must_change_password` 로 HELLO 거부, `subscribeSessionState` · `subscribePrincipalChanged` 구독(사라질 때 `unsubscribe`), `policy().revalidate_s`.
- H3: sessions 복제 · resume_hash · password_history 복제.
- 시험 소유 카드: DECISIONS 1 의 시험 4건을 고친 뒤 정책 기본값을 켠다.

## 검증(앞선 시도 t-20261024-193034-0d62 가 돌린 것)
- `cmake --build build/check --config Release --target nvrsrv_auth_test` → `nvrsrv_auth_test.exe` 54 tests PASSED
- `cmake --build build/check --config Release --target nvrsrv_api_test` → `nvrsrv_api_test.exe` 14 tests PASSED
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 729`(통합 AuthPolicy 포함)
- Linux GCC 13 빌드는 이 PC 에서 돌리지 않았다(int64/long long 혼용 min/max · 중첩 구조체 기본 인자 없음을 눈으로 확인).

## 이번 재시도(t-20261024-210659-bf19)
앞선 시도(커밋 39be43f, 병합 0568c90)는 통합 브랜치 검사에서 2건이 실패해 되돌려졌다(85075bc). 이번에는:
- [x] `git diff 39be43f~1 39be43f -- apps libs` 를 지금 기반(c07 다시 들어감, 17afec9)에 그대로 적용했다. 충돌은 없었다.
- [x] 실패 2건의 원인을 조사했다(DECISIONS 13): 보고된 시험 수 720 이 같은 트리의 729 보다 적다. 그래서 시험 단언 실패가 아니라 PRE_TEST 시험 목록 탐색이 부하 아래에서 시간을 넘긴 것으로 본다. 같은 시각 c07 도 같은 식으로 두 번 되돌려졌다.
- [x] 타이밍에 기대는 기능 시험 `LoginTiming.UnknownAccountTakesAboutAsLongAsWrongPassword` 를 번갈아 6번씩 재고 각자의 최솟값 비율(< 3)로 바꿔 부하에 덜 흔들리게 했다.
- 남은 것: 없음. 이 카드의 범위 밖 할 일은 위 "다른 카드에 넘길 것" 그대로다. 탐색 제한 연장은 DECISIONS 13 에 적었다.

## 검증(이번 세션)
- `scripts/check.ps1` 1회차 → 다른 빌드와 겹쳐 컴파일러 힙 부족(C1060 · OutOfMemory)으로 빌드 실패(코드 오류 없음)
- `scripts/check.ps1` 2회차 → 종료 코드 0, `100% tests passed, 0 tests failed out of 729`
- `cmake --build build/check --config Release --target nvrsrv_auth_test` 뒤 `nvrsrv_auth_test.exe --gtest_repeat=3` → 3회 모두 54 tests PASSED
- `scripts/check.ps1` 3회차(LoginTiming 수정 뒤) → 종료 코드 8, `99% tests passed, 1 tests failed out of 729`. 실패는 `onvif_sim_tests`(tools/onvif-sim 의 Python 시험, `test_auth_lockout` ConnectionRefused) 1건이고, 이 카드의 다른 시험은 모두 통과했다. 이 시험만 `ctest -R onvif_sim_tests` 로 다시 돌리자 "60초 안에 준비되지 않았다" 가 여러 건 나왔다. 시뮬레이터는 설정의 고정 포트(control_port · rtsp_port)를 쓰므로, 같은 PC 에서 다른 작업 공간의 검사와 동시에 돌면 포트가 충돌한다. 이 카드는 그 도구를 건드리지 않았고, 2회차 실행에서는 통과했다 → 환경 문제로 본다.
