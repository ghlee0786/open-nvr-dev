# PLAN — c4: nvr.db · oplog · 인증/권한/감사 · REST 틀과 관리 라우트

factory f-20261023-213639-5880 의 카드 c4. 계약 5(아래 "계약 원문 위치")를 그대로 구현한다.
쓰기 허용 경로: `apps/nvr-server/src/{db,auth,api}/**`, `apps/nvr-server/tests/{db,auth,api}/**`.

## 목표
- src/db → `nvrsrv_db`: SQLite(WAL, foreign_keys 끔) 연결 하나 + recursive_mutex, 버전 마이그레이션, 계약 테이블, 기본 프로파일 시드, upsert/remove + oplog 같은 트랜잭션, oplogAfter · applyReplicated · snapshot/loadSnapshot · subscribe, 저장소(Camera/Region/Group/User/Role/Layout).
- src/auth → `nvrsrv_auth`: PBKDF2 비밀번호(정책 9자 · 영문/숫자/특수), 5회 실패 10분 잠금, 세션(토큰 해시만 · 유휴 30분 · 절대 12시간 · session_limit · allowed_ips), PermissionEvaluator(R8.3), AuditLog(HMAC 체인).
- src/api → `nvrsrv_api`(httplib PUBLIC): ApiServer · 오류 형식 · WriteGuard, registerCoreRoutes(R12 의 auth · me · me/layout · cameras · cameras/:id/recording · regions · groups · users · roles · audit).
- 시험: tests/db · tests/auth · tests/api(nvr_server_test, kc_init, password_iterations 1000).
- 기준: `scripts/check.ps1` 통과.

## 진행
- [x] 계약 5 원문 확보 — 작업 프롬프트에서 잘려 있어 `D:/workspace_cpp/nvr/.git/harness/factory/f-20261023-213639-5880/run.json` 의 `plan.contracts` 에서 읽었다(읽기만).
- [x] src/db: `database.h/.cpp`(Database · OplogEntry · Change), `repos.h/.cpp`
- [x] src/auth: `auth.h`, `auth_service.cpp`, `permissions.cpp`, `audit_log.cpp`
- [x] src/api: `api_server.h/.cpp`, `core_routes.h/.cpp`
- [x] tests/db: `nvrsrv_db_test`(13 case) — oplog 쓰기마다 · seq 단조 · 실패 트랜잭션 롤백, applyReplicated 로 다른 DB 에 같은 행 · 같은 oplog, snapshot→loadSnapshot 같음 · 이어 받기, 통지(커밋 뒤 · 복제 · 스냅숏 · 구독 해제), 저장소 왕복(JSON 열 · "" ↔ NULL · password_enc 유지 · updateFields), 지역 하위, 그룹 순서
- [x] tests/auth: `nvrsrv_auth_test`(19 case) — 정책, 해시 형식, 로그인 · 토큰 해시만 저장, 5회 잠금 · 해제 · 성공 시 초기화, 유휴/절대 만료, session_limit · allowed_ips(CIDR), 비활성 사용자, 비밀번호 변경, bootstrapAdmin, 감사 체인(변조 · 삭제 · 다른 키), 권한(A>B>C 상속 · 카메라 deny > region allow · 두 프로파일 OR + deny 우선 · group · 72시간 제한 73h 거부/71h 허용 · 무제한 섞임 · 기본 프로파일)
- [x] tests/api: `nvrsrv_api_test`(9 case) — 로그인 성공(LoginResponse) · 실패 · 5회 잠금 · 깨진 JSON 400, 토큰 없음 401 · 권한 없음 403, 관제요원 + 프로파일 사용자 목록에서 권한 없는 카메라 빠짐 · effective_perms · groups, 카메라 CRUD · 비밀번호 seal · 녹화 설정 검증, layout 409, 감사 체인 verifyChain, WriteGuard 503, 지역 · 그룹 · 사용자 · 프로파일 CRUD · 비밀번호 변경
- [x] DECISIONS.md 기록(11개)
- [x] 전체 `scripts/check.ps1` 통과(아래 "검증")

## 코드 위치 · 구조(새로 온 사람용)
- 빌드: `apps/nvr-server/CMakeLists.txt`(c2 소유)가 `nvr_server_module` · `nvr_server_test` 를 주고 src/* · tests/* 를 이름순으로 add_subdirectory 한다. 우리 폴더의 CMakeLists.txt 는 그 함수만 부른다.
- include 는 src 기준: `#include "db/database.h"`, `"db/repos.h"`, `"auth/auth.h"`, `"api/api_server.h"`, `"api/core_routes.h"`. ISecretBox 는 `"common/common/interfaces.h"`.
- `Database`: 모든 공개 함수가 recursive_mutex 를 잡는다. `transaction()` 은 깊이 계수로 겹침을 합치고, 커밋 뒤 잠금을 놓은 다음 구독자에게 Change 를 알린다. 복제 테이블 목록은 `Database::replicatedTables()`. 로컬 테이블(sessions · user_lockout · audit · cluster_state)은 `exec()` 로 oplog 없이 쓴다. 행 JSON 은 BLOB 을 `{"$b64":…}` 로 쓴다.
- 저장소: 문자열 "" ↔ NULL, JSON 필드는 JSON 문자열 열. `CameraRepo::put` 은 created_us 를 보존하고 updated_us 를 지금으로 둔다.
- `AuthService::login` 은 PBKDF2 를 DB 잠금 밖에서 하고, 잠금 계수 · 세션 수 검사는 잠금 안에서 한다. 토큰은 kc_random 32B 소문자 hex, DB 에는 hex(SHA-256(token 문자열)).
- `PermissionEvaluator`: 카메라의 지역과 조상 지역 · 그룹을 모아 프로파일 규칙과 맞춘다. 없는 카메라는 0.
- `AuditLog`: chain = HMAC(audit_key, prev_chain ‖ JSON 배열 [id, ts_us, user_id, username, action, target, detail, ip]). 쓰기는 한 트랜잭션.
- `ApiServer`: pre-routing 에서 WriteGuard(GET · /api/v1/auth/* · /api/v1/cluster/* 제외), exception handler 에서 json/logic_error → 400 · 그 밖 → 500, error handler 가 빈 본문 오류(404 등)를 오류 형식으로 채운다. 라우트는 start 전에 등록한다.
- 감사 action 이름: auth.login · auth.login_failed · auth.logout · auth.password(_failed) · camera.create/update/delete/recording · region.* · group.create/update/delete/members · user.* · role.*

## 검증(이 세션에서 돌린 명령과 결과)
- `cmake --build build/check --config Release --target nvrsrv_db_test` → 경고 0, `build/check/bin/Release/nvrsrv_db_test.exe` → `[  PASSED  ] 13 tests.`
  (처음에는 4개 실패: ① `json(c).items()` 임시 객체 수명 문제 ② `ON CONFLICT DO UPDATE` 가 NOT NULL 에 먼저 걸림 → 각각 고침)
- `--target nvrsrv_auth_test` → 경고 0, `[  PASSED  ] 19 tests.`
- `--target nvrsrv_api_test` → 경고 0, `[  PASSED  ] 9 tests.`(1.3초)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 126`(DISABLED 보조 2개는 Not Run), ctest 26.8초, 빌드 로그의 `warning C` 0건
- 병렬 확인: `ctest --test-dir build/check -C Release -R "ApiTest|AuthTest|PermissionTest|DatabaseTest|ReposTest|PasswordPolicy" -j 8` → `100% tests passed, 0 tests failed out of 41`

## 남은 일 · 다른 카드에 넘길 것
- 계약 밖 파일을 고칠 필요는 없었다.
- c9(cluster)는 `Database::oplogAfter/applyReplicated/snapshot/loadSnapshot/setEpoch` 와 `ApiServer::setWriteGuard` 를 쓴다. loadSnapshot 이 epoch 도 맞춘다(DECISIONS 2).
- c10(app)은 `AuditLog` 에 줄 audit_key 를 정해야 한다(예: KEK 로 감싼 값 · settings 가 아닌 로컬 보관). `bootstrapAdmin` 은 정책을 강제하지 않는다(DECISIONS 11).
- SSE(`/api/v1/events/stream`)와 probe · discovery · diagnostics · 녹화 조회 라우트는 다른 카드 범위이다.

## 계약 원문 위치
- 계약 전체: factory run.json 의 `plan.contracts`(위 경로). 이 카드는 "[5. nvr.db · 인증 · REST 틀 — c4 …]" 절.
- PRD: `docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md` R5.3(cameras) · R6(녹화 설정) · R7.2(oplog) · R8(권한) · R11(화면 구성) · R12(REST).
