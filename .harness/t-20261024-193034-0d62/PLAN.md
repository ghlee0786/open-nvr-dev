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

## 검증(이 세션에서 돌린 것)
- `cmake --build build/check --config Release --target nvrsrv_auth_test` → `nvrsrv_auth_test.exe` 54 tests PASSED
- `cmake --build build/check --config Release --target nvrsrv_api_test` → `nvrsrv_api_test.exe` 14 tests PASSED
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 729`(통합 AuthPolicy 포함)
- Linux GCC 13 빌드는 이 PC 에서 돌리지 않았다(int64/long long 혼용 min/max · 중첩 구조체 기본 인자 없음을 눈으로 확인).
