# PLAN — O6 서버 · O6/O7 REST · 운영 중 처리 (factory f-20261025-175155-3c17 카드 c3)

## 목표
작업 목록 O6 의 서버 부분과 O6 · O7 의 REST · 운영 중 처리를 계약 [B] · [C] · [D] · [E] 대로(c1 · c2 결과 위에서) 끝내고,
c1 · c2 가 바꾼 계약까지 PRD 에 적는다.
계약 원문 전체는 `.git/harness/factory/f-20261025-175155-3c17/run.json` 의 `plan.contracts` 에 있다(작업 지시문에는 [C] 부터 잘려 있었다 —
`git rev-parse --git-common-dir` 아래).

## 진행
- [x] `apps/nvr-server/src/integrity/integrity_monitor.{h,cpp}` — IntegrityMonitor: 설치 폴더 찾기 · 모드(Dev 판 Mode::Dev / 설치판 modeFromModuleInfo) ·
      verifyInstall + judge(profile) · 매니페스트 없음(설치판 거부 · Dev 판 unverified) · ConfigMacGuard 결과와 합친 상태 · 주기 스레드(Options::period) ·
      verifyNow · writesAllowed · onConfigTamper(c2 의 on_tamper 를 여기로) · toJson(계약 [E] 응답 모양)
- [x] `integrity/profile_command.{h,cpp}` — `--set-profile`: 로컬 관리자 확인 → 설정 MAC 대조 → product.profile 만 다시 씀(ordered_json) → resealAll → 감사 config.profile
- [x] `integrity/reseal_command.{h,cpp}` — `LocalAdmin` · `checkLocalAdmin()` 를 헤더로 꺼냄(두 명령이 함께 씀)
- [x] `app/config.{h,cpp}` — `Config::product.profile`("standard" 기본, 그 밖 값은 runtime_error)
- [x] `app/main.cpp` — `--set-profile standard|certified`(틀린 값 · 다른 명령과 함께 → 2), usage 한 줄. `--version` · `/system/version` 은 없어 만들지 않았다.
- [x] `app/server.cpp` — AuditLog · ConfigMacGuard 뒤 IntegrityMonitor 시동 판정(Refuse → 1), config_mac.start 의 on_tamper → monitor.onConfigTamper, monitor.start/stop,
      `api.setIntegrityGuard`, `routes.integrity_monitor`
- [x] `api/route_context.h` — 전방 선언 + `integrity_monitor` 포인터(기존 `integrity` 포인터는 그대로)
- [x] `api/api_server.{h,cpp}` — `setIntegrityGuard`(setWriteGuard 와 따로) → 503 mgmt_readonly. 제외: GET · /auth/* · /cluster/*(기존 조기 통과) · /integrity/* · /audit*
- [x] `api/routes_integrity.cpp` — POST /api/v1/integrity/verify(system.config + 재인증 unlock — DECISIONS 1) · GET /api/v1/integrity/status
- [x] `auth/audit_log.cpp` — `{"config.profile","security"}`
- [x] PRD — R21.8 표 · 프로파일 · CLI 공통 규칙 · "매니페스트 형식(format 2)" · "서버의 제품 무결성 동작" · "설정 MAC" 절, REST 표(verify 응답 · status 행),
      오류 코드 표 mgmt_readonly, 감사 카탈로그(integrity.third_party_modified · config.profile)
- [x] 단위 시험 `apps/nvr-server/tests/integrity/integrity_monitor_test.cpp`(9개) + CMakeLists 에 NVR_SIGN_EXE · NVR_TEST_DLL_FILE · NVR_DEV_SIGNING_KEY
- [x] 통합 시험 `apps/nvr-server/tests/integration/integrity_startup_test.cpp`(2개)
- [x] `scripts/check.ps1` 전체 — 결과는 아래 "검증"(무관한 흔들림 1개)

## 설계 요점(새로 보는 사람용)
- 서버 시동 순서(server.cpp): KeyStore → DB → AuthService · AuditLog → ConfigMacGuard 생성 → **IntegrityMonitor::startupCheck(제품)** → ConfigMacGuard::startupCheck(설정) →
  config_mac.start(on_tamper → monitor) → monitor.start(하루 1회) → ApiServer(+ setIntegrityGuard) → 라우트 등록 → REST 열기.
- 판정 · 로그 · 감사는 모두 monitor 안: Refuse → critical `server.integrity_failed` + 감사 integrity.failed(target product), Modified → warn `integrity.third_party_modified` + 감사,
  Pass → 감사 integrity.check. 매니페스트 없는 Dev 판은 warn `integrity.no_manifest` 만(감사 없음 — 기존 시험의 감사 행 수를 바꾸지 않게).
- 운영 중 실패(verifyNow 의 제품 Refuse · 설정 MAC 불일치 · 감시 스레드 on_tamper) → `fail()`: critical `integrity.failed` 로그 · 감사 · `writes_allowed_=false`(되돌리지 않음, DECISIONS 3).
- 상태 `ok` = 쓰기를 막을 까닭이 없음. `product.ok` = 매니페스트와 똑같음(DECISIONS 2). config 부분은 `ConfigMacGuard::lastResult()` 를 그때 읽는다.
- 설정 MAC 재대조는 1초 동안 다시 본다(구독 콜백이 잠금 밖이라 생기는 틈, DECISIONS 4).

## c1 · c2 에서 넘겨받아 PRD 에 적은 계약
- c1: 기본 lgpl 규칙에 Linux `lib<이름>*.so*`, `--lgpl` glob('/' 있으면 상대 경로), 잘못된 항목 · 모르는 format/scope = 서명 실패, product_version · channel · key_id 는 signature_ok 일 때만.
- c2: 운영 중 탐지 로그 `integrity.failed`(target config), CLI 로그 `integrity.reseal_denied` · `integrity.config_resealed` · `integrity.reseal_failed`, 감시 경고 `integrity.config_mac_tick_failed`,
  config.reseal 감사 detail, 명령 둘 이상 → 2, 업그레이드 전 설치는 record:missing 으로 거부 → --reseal-config.

## 검증(이 세션에서 실행)
빌드 폴더는 `build/check`(check.ps1 과 같은 곳, VS 18 2026 — 이 PC 에는 VS 18 만 있다).
- 구성 `cmake -S . -B build/check -G "Visual Studio 18 2026" -A x64 -DNVR_DEPS=C:\workspace_cpp\nvr-deps` → 0, 첫 전체 빌드 → 0
- `cmake --build build/check --config Release --target nvr-server` → 0(경고는 기존과 같은 C4996 deprecated 뿐)
- `build/check/bin/Release/nvrsrv_integrity_test.exe` → 16/16 통과(ConfigMac 7 + Monitor 9: CleanInstallPasses · OwnTamperRefusesAtStartupInBothProfiles ·
  LgplTamperRefusedInCertified · LgplTamperInStandardIsModifiedAndContinues · RuntimeTamperRestrictsWrites · PeriodicCheckFindsTamper · MissingManifest ·
  ConfigMacFailureRestrictsWrites · ConfigTamperCallbackRestrictsWrites)
- `nvr_server_integration_test.exe --gtest_filter=IntegrityStartup.*` → 2/2 통과(OwnFileTamperRefusesStart 17 s · LgplTamperProfilesVerifyAndRuntimeRestriction 15 s)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 8: "99% tests passed, 1 tests failed out of 1007"(실행 3443 s — 다른 작업자 빌드와 겹쳐 시험마다 ~3 s).
  실패 1개 `MediaTlsTest.NinthUnauthenticatedConnectionFromSameIpIsRejected`(media_tls_test.cpp:169 "9번째 연결이 거절되지 않았다") — Media 리스너의
  IP 별 미인증 연결 상한 시험으로 이 작업이 건드린 코드(REST ApiServer · integrity · app)와 무관하고, 부하 아래 타이밍에 흔들린 것.
  곧바로 `ctest --test-dir build/check -C Release -R "MediaTlsTest|IntegrityStartup|ConfigMacServer|Monitor\."` → 29/29 통과(그 시험 포함).
  나머지 서버를 띄우는 기존 통합 시험(e2e · cluster · audit · auth_policy · config_mac 등)은 매니페스트 없는 빌드 폴더에서 unverified 로 그대로 통과했다.
- [x] 위 체크 항목 `scripts/check.ps1` — 흔들린 무관한 시험 1개 말고 모두 통과

## 알려진 한계 · 남은 일
- Linux 빌드 · 시험은 이 PC 에서 돌리지 않았다(플랫폼 분기는 실행 파일 경로 · 통합 시험의 가짜 lgpl 이름 · 라이브러리 확장자뿐).
- 하루 1회 검사가 실패하면 그 뒤 매일 integrity.failed 를 다시 남긴다(경보 반복 — 의도).
- `GET /system/version` · `--version` 은 아직 없다. 생기면 `configuration` 필드를 IntegrityMonitor::status() 에서 더한다(PRD 에 적음).
- `profile_command.cpp` · `reseal_command.cpp` 는 server.cpp 와 같은 옛 열기 길(KeyStore::openOrCreate · AuditLog(Database&))을 쓴다 — A1 등이 server.cpp 의 열기 방식을 바꾸면 함께 바꾼다.
