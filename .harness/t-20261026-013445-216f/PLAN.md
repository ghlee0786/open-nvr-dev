# PLAN — t-20261026-013445-216f

## 목표
factory f-20261025-175155-3c17 의 통합 브랜치를 main 에 합치기 위한 운반 작업. 코드는 고치지 않는 것이 원칙이다.
다만 하네스가 main 과 합치다 충돌을 알렸으므로, 충돌을 풀고 양쪽 의도를 모두 남긴다.

## 진행
- [x] 1~2턴: 운반만 했다(코드 변경 없음).
  - `scripts/check.ps1` 은 ctest 1011개 중 753번까지 모두 Passed 였다.
  - 754번 `fuzz.sdp.corpus` 를 도는 중에 실행 시간 한도로 강제 종료됐다.
- [x] 3턴: main 합치기 충돌 해결
  - `apps/nvr-server/src/app/config.{h,cpp}`: 양쪽을 다 남겼다. 브랜치의 `product.profile`, main 의 `onvif` discovery(`c.discovery`) 다.
  - `apps/nvr-server/src/app/server.cpp`: 양쪽 `RouteContext` 필드를 다 채운다(`integrity_monitor` 와 `events` · `clock` · `sse`).
  - `apps/nvr-server/src/app/main.cpp`
    - 머리 주석 · include · 인자 해석 · usage 를 합쳤다.
    - `--reseal-config` · `--set-profile` · `--gen-cert`/`--import-cert` · 하위 명령(keys · --doctor · 서비스)은 서로 함께 쓸 수 없다.
    - 두 무결성 명령은 `app::openKeys` 와 `app::migrateAuditKeyFile` 로 키를 연 뒤 실행한다(DECISIONS 1).
  - 충돌은 아니지만 main 의 키 모델과 맞지 않던 곳도 고쳤다(옛 `KeyStore::openOrCreate` · `cfg.kek_iterations` · `passphrase` 사용):
    - `apps/nvr-server/src/integrity/reseal_command.{h,cpp}` · `profile_command.{h,cpp}`: 열린 `db::Database&` · `KeyStore&` 를 받는다.
    - `apps/nvr-server/src/integrity/audit_key.{h,cpp}`: `loadAuditKey(ks)` 가 `nodeKey(NodeKeyKind::Audit)` 를 읽는다. server.cpp 와 같은 감사 키다.
    - `apps/nvr-server/tests/integration/integrity_startup_test.cpp`: `kek_passphrase` · `kek_iterations` 대신 `testKeyStoreConfig()` 를 쓰고, `peer_port` 도 따로 받는다.

## 검증
- 충돌 표시: `apps` 아래 `^(<<<<<<<|=======|>>>>>>>)` 검색 결과 0건.
- 빌드 · 시험: 이 세션에서는 돌리지 못했다.
  - `scripts/check.ps1` 실행(중첩 PowerShell)과 cmake 위치 탐색이 권한 정책에 막혔다.
  - 따라서 컴파일 · 시험 통과는 확인되지 않았다. 하네스가 합친 뒤 검사를 다시 돌린다.
- 손으로 확인한 것:
  - `RouteContext` 에 네 필드가 모두 있다(`api/route_context.h`).
  - `NodeKey::key` 는 `kcrypto::SecretBytes` 이고, server.cpp 와 같은 식으로 복사한다.
  - `ConfigMacGuard(db::Database&, ...)` 의 인자 이름 `db` 는 기존 config_mac.cpp 와 같은 관례다.

## 남은 일
- accept: 합치기를 마무리한 뒤 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 을 돌린다.
- 특히 `nvrsrv_integrity` · `nvr-server` 의 컴파일과 통합 시험 `ConfigMacServer.*` · `IntegrityStartup.*` 를 확인한다.
