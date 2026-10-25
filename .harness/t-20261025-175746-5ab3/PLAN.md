# PLAN — O7 설정값 MAC (factory f-20261025-175155-3c17 카드 c2)

## 목표
작업 목록 O7 · PRD R21.8 '설정값' 행을 계약 [C] · [D] 그대로 구현한다: ConfigMacGuard(시동 대조 · 운영 중 감시) ·
`nvr-server --reseal-config` · Config::config_file. c3 가 이어서 Guard 를 RouteContext 로 넘기고 PRD 를 고친다.

계약 원문 전체는 `.git/harness/factory/f-20261025-175155-3c17/run.json` 의 plan(계약 [C] · [D])에 있다
(작업 지시문에는 [C] 가 잘려 있었다).

## 진행
- [x] `apps/nvr-server/src/integrity/` 새 영역: CMakeLists.txt(nvr_server_module(integrity …) + Windows advapi32 · user32)
- [x] `config_mac.{h,cpp}`: protectedTables · ConfigMacResult · loadConfigMacKey · ConfigMacGuard
- [x] `audit_key.{h,cpp}`: server.cpp 의 loadAuditKey 와 같은 규칙의 도우미(계약 [C])
- [x] `reseal_command.{h,cpp}`: runResealConfig — KeyStore → 로컬 관리자 확인(개발 판 NVR_TEST_ASSUME_LOCAL_ADMIN=1 우회) → resealAll → 감사 config.reseal(성공 · 거부)
- [x] `app/config.{h,cpp}`: Config::config_file(loadConfig 가 읽은 파일의 절대 경로, 없으면 빈 경로)
- [x] `app/main.cpp`: `--reseal-config`(--gen-cert 등과 함께 주면 인자 오류 2) · usage 한 줄
- [x] `app/server.cpp`: AuditLog 뒤 Guard → startupCheck 실패면 critical `server.config_integrity_failed` + 감사 `integrity.failed` + 1 반환, 성공이면 start(on_tamper: critical `integrity.failed` + 감사), shutdown 에서 stop. Guard 는 runServer 지역 변수 `config_mac`.
- [x] 단위 시험 `apps/nvr-server/tests/integrity/`(nvrsrv_integrity_test)
- [x] 통합 시험 `apps/nvr-server/tests/integration/config_mac_test.cpp`
- [x] 빌드 · 단위 시험 · 통합 시험 실행(모두 통과)
- [~] scripts/check.ps1 — 987개 중 986개 통과, 실패 1개는 무관한 빌드 id 불일치(아래 검증 기록)

## 설계 요점(새로 보는 사람용)
- MAC = HMAC-SHA256(config_mac 키, "nvr-config-mac/1\0" ‖ 대상 이름 ‖ "\0" ‖ 정규 바이트). 대상 이름은 "table:<이름>" · "file:nvr-server.json".
  테이블 정규 바이트 = PK 순 `SELECT *` 행 JSON(키 정렬, BLOB 은 {"$b64"}, UTF-8 아닌 TEXT 는 {"$hex"})을 '\n' 으로 이음. 없는 테이블 = 빈 바이트.
- 기록 = cluster_state "config_mac/v1" = {"file":hex|null,"tables":{이름:hex},"sealed_us"} (노드 로컬).
- 자기 쓰기 판별: 같은 연결의 `PRAGMA data_version` 이 지난 확인 때와 같으면 자기 쓰기뿐 → 다시 계산해 기록. 다르면 기록과 대조만 하고 다르면 on_tamper(한 번) · 그 뒤 기록 갱신 중지.
  읽기와 계산은 db 뮤텍스 아래 `BEGIN … COMMIT` 한 트랜잭션(WAL 스냅숏). 기록 쓰기도 그 트랜잭션 안이라 사이에 외부 커밋이 있으면 SQLITE_BUSY_SNAPSHOT 으로 실패하고 다음 주기에 다시 본다.
- 갱신 시점 두 가지: ① `Database::subscribe` 콜백 — 보호 테이블 upsert/remove/applyReplicated/loadSnapshot 직후 그 테이블만(쓰기 스레드에서 곧바로 → 강제 종료에도 거짓 탐지 없음) ② 1초 감시 스레드 — `sqlite3_total_changes64` 가 바뀌었거나 data_version 이 바뀌었을 때 전체 계산, 아니면 파일만 확인. `stop()` 이 마지막 한 번 더 돈다.
- 보호 테이블에 대한 `exec` 쓰기는 지금 코드에 없다(grep 확인) — 있어도 감시 주기가 반영한다.

## 알려진 한계 · 남은 일
- 기존 설치(기록 없음 + users 있음)는 업그레이드 뒤 첫 시동이 "record:missing" 으로 거부된다 — 계약대로이며 `--reseal-config` 로 푼다. 보호 테이블을 고치는 새 마이그레이션도 같다(c3 가 PRD 에 적을 것).
- 서버가 도는 동안 다른 프로세스가 nvr.db 의 아무 테이블에나 커밋하고 같은 1초 안에 서버도 보호 테이블을 쓰면 거짓 탐지가 날 수 있다(data_version 방식의 한계, 운영에서 다른 쓰기 프로세스는 없다).
- `reseal_command.cpp` 는 server.cpp 와 같은 길(KeyStore::openOrCreate · 옛 AuditLog(Database&))로 연다 — A1 등이 server.cpp 의 열기 방식을 바꾸면 함께 바꿔야 한다.
- c3 몫: RouteContext 로 Guard 넘기기 · 쓰기 제한 · `--set-profile` · PRD 갱신(아래 '바뀐 계약').

## 바뀐 계약(c3 가 PRD 에 적을 것)
- 계약 [C] 그대로. 더한 것: 운영 중 탐지 로그 이벤트 이름 `integrity.failed`(target config) · CLI 로그 `integrity.reseal_denied` · `integrity.config_resealed` · `integrity.reseal_failed` · 감시 실패 경고 `integrity.config_mac_tick_failed`.
- config.reseal 감사: 거부면 result denied · reason not_admin|remote_session, 성공이면 detail {mismatched(봉인 전 불일치), local_admin(elevated|root|test_assume)}.
- `--reseal-config` 와 `--gen-cert`/`--import-cert` 를 함께 주면 인자 오류(2).

## 검증 기록
빌드 폴더는 소유 경로 제약 때문에 `$TEMP\b` 를 썼다(VS 2026 생성기 — 이 PC 에는 VS 18 만 있다).
- 구성: `cmake -S . -B $TEMP\b -G "Visual Studio 18 2026" -A x64 -DNVR_DEPS=C:\workspace_cpp\nvr-deps` → 성공
- 빌드: `cmake --build $TEMP\b --config Release --target nvrsrv_integrity_test nvr-server nvr_server_integration_test` → 성공(경고는 server.cpp 와 같은 deprecated C4996 뿐)
- 단위: `nvrsrv_integrity_test.exe` → 7/7 통과(FreshDatabaseIsSealed · OwnWritesKeepRecordCurrent · ExternalEditIsDetectedAndRecordKept · ConfigFileByteChangeIsDetected · MissingRecordWithUsersFails · OtherKeyDoesNotMatch · KeyComesFromKeyStoreNodeKey)
- 통합: `nvr_server_integration_test.exe --gtest_filter=ConfigMacServer.*` → 3/3 통과(OfflineEditRefusesStartUntilReseal · OnlineEditIsReported · NormalWritesSurviveRestart)
- 전체: `scripts/check.ps1 -BuildDir $TEMP\b` → 987개 중 986개 통과. 실패 1개 `KcApi.ModuleInfoIdentifiesBuild`:
  kcrypto 모듈 정보의 커밋 해시 "40ce164…" 와 시험이 기대한 "f475223…" 가 다르다. 첫 구성(40ce164) 뒤 하네스가 턴 커밋을 만들어
  HEAD 가 바뀌었고, check.ps1 의 재구성 때 kcrypto 산출물은 다시 빌드되지 않아 생긴 증분 빌드 문제다(kcrypto 는 이 작업이 건드리지 않았다).
  새 build/check(수락 때 하네스가 도는 방식)에서는 생기지 않는다. cluster · e2e · auth_policy · audit · edition_server 등
  서버를 띄우는 기존 시험은 모두 거짓 탐지 없이 통과했다.
