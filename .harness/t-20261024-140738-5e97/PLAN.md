# PLAN — c01 기반 정리(CMake glob · 라우트 파일 분할 · auth.h 분할 · nvr.db 마이그레이션 틀)

factory f-20261024-135341-e663 의 카드 c01. 동작을 바꾸지 않는 구조 정리로, 뒤 카드들이 서로 다른 파일만 고치게 한다.
계약 전문은 `.git/harness/factory/f-20261024-135341-e663/run.json` 의 `plan.contracts`([빌드 골격] · [REST 라우트 파일] ·
[nvr.db 마이그레이션]) 에 있다(작업 지시문에는 3000자에서 잘려 있다).

## 목표 · 완료 기준
- 기존 시험 전부 통과(동작 변화 0) · 새 마이그레이션 시험 통과 · Linux 에서도 구성되는 CMake(플랫폼 분기).
- 판정: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 종료 코드 0.

## 진행
- [x] (1) CMake glob
  - `apps/nvr-server/CMakeLists.txt`: `nvr_server_glob(<out> <pattern>)`(*_win*.cpp 는 WIN32, *_linux*.cpp 는 UNIX 만),
    `nvr_server_module`(폴더 *.cpp + SOURCES(생성 소스), 전역 속성 NVR_SERVER_MODULES 에 등록),
    `nvr_server_test`(폴더 *_test.cpp + SOURCES, *_perf_test → `<이름>_perf_test` 라벨 perf · RUN_SERIAL,
    *_load_test → NVR_LOAD_TESTS 일 때 `<이름>_load_test` 라벨 load).
  - src 를 모두 더한 뒤 nvr-server 와 nvrsrv_api 가 NVR_SERVER_MODULES 전부를 링크(DECISIONS 1).
  - `src/app`: nvrtls · nvrintegrity · nvrstore · nvrcore · kcrypto + WIN32 시스템 라이브러리 7개.
  - `src/api`: 위 다섯 라이브러리 링크.
  - 모든 src/<area> · tests/<area> CMakeLists 에서 소스 목록 제거. tests/integration 은 `SOURCES server_env.cpp` + NVR_SERVER_EXE 유지.
    tests/support · tests/playback 의 도우미 라이브러리는 폴더의 *_test.cpp 가 아닌 .cpp 를 glob.
  - tests/fuzz 는 그대로(DECISIONS 5).
- [x] (2) 라우트 파일 분할
  - `api/route_context.h`: RouteContext(기존 의존 + 앞으로 쓸 포인터, 아직 없는 형은 전방 선언) + 공용 도우미
    (body · merged · contains · newId · ok · auditWrite).
  - `api/core_routes.{h,cpp}`: 등록 함수 12개 선언, registerCoreRoutes 는 등록 순서만. 옛 CoreDeps 오버로드는 시험용으로 남김(DECISIONS 2).
  - routes_auth(login · logout · password · me · me/layout) · routes_users(regions · groups · members · users · roles) ·
    routes_cameras · routes_system(system/health — server.cpp 에서 옮김) · routes_audit. 빈 틀: routes_security ·
    routes_admin · routes_diag · routes_snapshots · routes_exports · routes_integrity · sse.{h,cpp}.
  - `app/server.cpp`: RouteContext 를 만들어 지금 있는 서비스로 채운다(뒤에서 만드는 서비스는 만든 자리에서 채움).
- [x] (3) auth.h → auth_service.h · audit_log.h · permissions.h, auth.h 는 묶음 헤더.
- [x] (4) nvr.db 마이그레이션
  - `db/migrations/0001_base.sql`(기존 kMigrations[0] 그대로 + `PRAGMA user_version=1`, DECISIONS 6).
  - `db/CMakeLists.txt`: migrations/*.sql glob(CONFIGURE_DEPENDS) → `<빌드>/apps/nvr-server/src/db/migrations_gen.cpp`
    (바이트 배열, `file(CONFIGURE)` 라 내용이 같으면 다시 쓰지 않는다). 파일 이름이 `NNNN_<slug>.sql` 이 아니면 구성 실패.
  - `db/migrate.{h,cpp}`: `builtinMigrations()` · `applyMigrations(sqlite3*, span<const Migration>)` —
    schema_migrations(id, applied_us) 집합 비교, 번호 오름차순, 하나씩 트랜잭션. 비어 있고 user_version ≥ 1 이면 1 을 적용됨으로.
  - `Database::migrate()` 는 `applyMigrations(db_, builtinMigrations())` 만 부른다.
  - 시험 `tests/db/migrate_test.cpp`: 빈 DB → 전부 · 다시 열어도 그대로 · 0001 만 있는 DB → 나머지 ·
    중간 번호 빠짐 · user_version 설치 DB · 실패 되돌림/번호 겹침.
- [x] 빌드 · 시험 확인(아래 "검증")

## 검증(명령과 결과)
- `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=…` → 구성 성공, `build/check/apps/nvr-server/src/db/migrations_gen.cpp` 생성 확인.
- `cmake --build build/check --config Release --parallel` → exit 0(새 경고 없음 — C4996 경고는 원래 있던 것).
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → **exit 0**, `100% tests passed, 0 tests failed out of 623`
  (MigrateTest 6건 포함, 통합 시험 포함).
- `ctest -N -L perf` → MediaServerPerf 1건 + RtspClientPerf 2건(이전과 같은 대상 nvrsrv_media_perf_test · nvr_rtsp_perf_test, 라벨 perf 로 기본 검사 제외).
- Linux(GCC 13) 구성 · 빌드는 이 PC 에 환경이 없어 돌려 보지 못했다.

## 발견
- 작업 지시문의 계약은 잘려 있다 — 전문은 위 run.json.
- 기존 database_test 가 새 DB 의 `PRAGMA user_version == 1` 을 본다 → 0001 이 user_version 을 1 로 둔다.
- api_test.cpp(소유 밖)가 `registerCoreRoutes(api, CoreDeps{…})` 를 쓴다 → CoreDeps 오버로드를 남겼다.
- 이 PC 에는 Linux 환경(WSL · Docker)이 없다 — Linux 구성은 직접 돌려 보지 못했다. 플랫폼 분기는 `WIN32` · `UNIX` 로만 했고,
  GCC 의 "changes meaning" 규칙을 피하려고 RouteContext 의 형 이름을 모두 한정했다.

## 남은 일 · 뒤 카드에 알릴 것
- 새 영역 폴더는 `nvr_server_module(<area> DEPS …)` 한 줄짜리 CMakeLists 만 만들면 nvr-server · nvrsrv_api 에 링크된다.
- 새 시험 폴더는 `nvr_server_test(<이름> DEPS …)`.
- 마이그레이션은 `src/db/migrations/NNNN_<slug>.sql` 을 더하기만 하면 된다(CMake 재구성은 자동).
- RouteContext 에 전방 선언한 형의 이름공간: `nvr::store::EventIndex` · `nvr::server::api::SseHub` · `nvr::server::exports::ExportRunner`
  (모두 class). 정의하는 카드는 이 이름을 쓴다.
