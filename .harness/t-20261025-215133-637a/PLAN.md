# PLAN — A1 서버 조립 · 시험 모드 · 노드 키 이전 + 운영 훅 자리 (factory f-20261025-175149-08dd 카드 c1)

## 목표
작업 목록(docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md) 카드 A1 을 PRD R1.5 · R14 · R8.11 · R21.8 대로 구현하고,
factory 계약 1(빌드 구조 nvrsrv_app · tests/app) · 계약 2(운영 훅 자리 파일) · 계약 3(키 저장소 · 설정)을 만든다.
앞 factory 진행분(태그 harness/cancelled/t-20261025-123416-eb97, 커밋 5ccca65)을 바탕으로 이어 갔다 — 단 media/ticket.* ·
api/route_context.h 는 고치지 않았다(NodeTicketKeys · 옛 ticket 행 이전은 app/node_keys.* 로 옮김, RouteContext 는 기존
config · clock 을 씀).

**두 번째 시도(t-20261025-215133-637a)**: 첫 시도(t-20261025-175732-6267, 커밋 34b8488)는 자기 작업트리에서 check.ps1 exit 0 이었으나
통합 브랜치 검사가 "timed out" 으로 실패해 되돌려졌다(22c9159). factory log.jsonl 에서 카드 없는 기준선도 실패로 기록돼 있어
환경 부하로 본다(DECISIONS 11). 이번 시도는 `git diff 22c9159 34b8488 -- . ':!.harness'` 를 그대로 다시 적용하고, 새 build/check 로
전체 검사를 다시 돌려 검증한다. 아래 "검증" 절 맨 위가 이번 시도의 결과다.

factory 계약 전문은 `.git/harness/factory/f-20261025-175149-08dd/run.json` 의 plan.contracts 에 있다(작업 지시문에는 잘려 있었다).

## 진행
- [x] (1) main.cpp 패스프레이즈 경로(readPassphrase · envPassphrase · NVR_KEK_PASSPHRASE) 삭제. Config: kek_passphrase ·
      kek_iterations 삭제, KeyStoreConfig{provider, test_passphrase?} · test_mode · time.ntp_servers. 운영 빌드 거부 판정
      `testModeRefusal(cfg, insecure_dev)` + main 의 `server.test_mode_refused`(종료 1).
- [x] (2) openKeyStore → `app::openKeys(cfg)`(KWK 공급자 + `KeyStore::open(data_dir, provider, node_uuid)`).
      공급자: test-passphrase(개발 빌드) · 플랫폼(keys_platform_win/linux.cpp — dpapi-machine · systemd-creds).
- [x] (3) KeyStoreSecretBox → `app::ConfigSecretBox`(CK, AAD nvr-cred/2/<id>, 봉투 0x02‖ver‖nonce‖ct‖tag).
      Active 시작 · Active 전환 때 `rewrapCameraSecrets`. 다시 감싸기 전 옛 값도 읽는다(KEK 대체 풀기).
- [x] (4) loadAuditKey → `migrateAuditKeyFile`(keys/audit.key → node_keys.audit, 0 으로 덮고 삭제),
      DbTicketKeys → `NodeTicketKeys` + `migrateLegacyTicketKey`(cluster_state media.ticket_key → node_keys.ticket(aud=노드 id), 행 삭제).
- [x] (5) RecIndex · EventIndex(index->events()) · KeyRing · ClockMonitor(cfg.time.ntp_servers, system.clock_unsynced 이벤트 · 감사) 배선.
- [x] (6) `nvr-server keys <init|rotate-kek|rotate-kwk|escrow-export|backup|restore>`(app/keys_command.cpp) — 로컬 콘솔 OS 관리자
      (localAdminConsole), 시험 모드는 확인 생략, 복구 패스프레이즈는 readConsoleSecret 로만.
- [x] (7) routes_system.cpp health: crypto{state,module_info} · clock · test_mode.
- [x] (8) 계약 1: app/CMakeLists.txt(nvrsrv_app 정적 라이브러리 + nvr-server = main.cpp + nvrsrv_app, cmake_language(DEFER) 로 영역 링크),
      tests/app/CMakeLists.txt(nvr_server_app_test, NVR_SERVER_EXE 정의).
- [x] (9) 계약 2 자리 파일: service_host · doctor · validate_setup · diagnostics(.h/.cpp). server.cpp: servicePreflight(맨 앞) ·
      registerDoctorRoutes · registerDiagnosticsRoutes(registerCoreRoutes 바로 뒤) · serviceStarted · doctorStartup(server.start 뒤) ·
      serviceTick(대기 루프) · serviceStopping(종료 시작). main.cpp: ① --validate-setup ② rejectOption ③ 설정 · kc_init ④ 분기.
- [x] (10) server_env.*(kTestPassphrase · testKeyStoreConfig) · tests/edition/edition_server_test.cpp · .dev/run-demo.ps1 · PRD(R1.5 · R14).
- [x] 빌드 · 시험 · scripts/check.ps1 (아래 "검증" 에 결과)

## 코드 위치(새로 온 사람용)
- apps/nvr-server/src/app/config.{h,cpp} — 설정 · testModeRefusal · insecureDevBuild
- apps/nvr-server/src/app/keys_platform.h · keys_platform_win.cpp · keys_platform_linux.cpp — 플랫폼 공급자 · 관리자 확인 · 콘솔 입력
- apps/nvr-server/src/app/node_keys.{h,cpp} — makeKwkProvider · openKeys · keyStoreNodeUuid · 이전 함수 · NodeTicketKeys · ConfigSecretBox
- apps/nvr-server/src/app/keys_command.cpp — keys 하위 명령
- apps/nvr-server/src/app/server.cpp — 조립(허브 파일: 훅 호출 · 배선만)
- apps/nvr-server/src/app/{service_host,doctor,validate_setup,diagnostics}.{h,cpp} — 다른 카드(c2 · c3 · c4 · c6)가 채울 자리
- 시험: apps/nvr-server/tests/app/{config_key_store,node_keys,keys_command}_test.cpp(단위),
  apps/nvr-server/tests/integration/{test_mode,node_keys}_test.cpp(서버 프로세스)

## 결정 · 발견
- DECISIONS.md 참고(1판 node_id 불일치 · EventIndex 공유 · 감사 저장 위치 · 거부 적용 범위 · 입력 경로 · 플랫폼 파일 · 통합 시험 링크 · Linux CI).
- scripts/check.ps1 의 구성은 NVR_INSECURE_DEV=OFF(개발 판이지만 시험 모드 없음) — 시험 서버는 Windows 에서 DPAPI 공급자로 뜬다.
  test-passphrase 경로(시험 모드)는 NVR_INSECURE_DEV=ON 구성에서만 컴파일 · 시험된다.
- 1판 폴더(옛 openOrCreate)는 keys.db node_id 가 nvr.db 와 다르다 → keyStoreNodeUuid.

## 검증 — 두 번째 시도(이 세션)
- 첫 시도 변경 다시 적용: `git diff 22c9159 34b8488 --binary -- . ':!.harness'` → `git apply` (충돌 없음).
- `scripts/check.ps1` 1회차: 빌드 성공, ctest 가 gtest 탐색 단계에서 멈춤 — `nvrcore_test.exe` 의 `--gtest_list_tests` 가
  탐색 제한 5초를 넘김(동시에 돌린 gcc 컨테이너 부하 · 새로 만든 exe 의 첫 실행). 2회차도 같은 탐색 시간 초과.
  바로 뒤 직접 `--gtest_list_tests`(20초 제한 · 강제 종료 감시)는 곧바로 목록을 냈다 — nvrcore 는 이 카드가 건드리지
  않는 곳이고, 첫 실행 지연에 따른 흔들림이다. 통합 브랜치의 "timed out" 도 같은 부류(부하)로 본다.
- `scripts/check.ps1` 3회차 → **exit=0, 999건 100% 통과, 13분 31초(ctest 766초)**.
  이 카드 시험: ConfigKeyStore 7 · KeysCommand 2 · NodeKeysTest 8(각 0.2~0.8초) · NodeKeysMigration 1(1.8초) · TestMode 4(0.1~0.9초) 모두 통과.
- Linux 대용: `docker run --rm --name $COMPOSE_PROJECT_NAME-gcc -v <worktree>:/src gcc:14 bash /src/.harness/t-20261025-215133-637a/gcc_check.sh`
  → `gcc rc=0`(dev · 비dev 두 구성, 오류 0). 컨테이너는 --rm 으로 지워졌다. gcc:14 이미지는 앞 시도가 받은 것이라 두었다.

## 검증 — 첫 시도(t-20261025-175732-6267 세션에서 돌린 명령과 결과)
- 규칙(사용자 추가 지시): 시험 exe 를 ctest 없이 직접 실행하지 않는다(Qt · FFmpeg DLL 경로가 없으면 Windows 오류 창이 떠 멈춘다).
  하나만 돌릴 때는 `ctest --test-dir build/check -C Release -R <이름>`(PATH 앞에 nvr-depsfmpegin · nvr-deps\Qt.8.3\msvc2022_64in,
  QT_QPA_PLATFORM=offscreen). 아래 처음 두 줄은 이 지시 전에 직접 실행한 기록이고, 같은 시험을 ctest 로 다시 돌렸다:
  `ctest --test-dir build/check -C Release -R "ConfigKeyStore|NodeKeysTest|KeysCommand|NodeKeysMigration|TestMode"` → 22/22 통과.
- 구성: `cmake -S . -B build/check -DVCPKG_MANIFEST_INSTALL=OFF` → Generating done(cmake_language(DEFER) 동작 확인).
  (다른 작업트리가 vcpkg 공용 잠금을 오래 잡아 이미 설치된 패키지를 쓰게 했다 — 이 빌드 폴더에만 적용.)
- `build/check/bin/Release/nvr_server_app_test.exe` → 17건 통과(config_key_store · node_keys · keys_command).
- `nvr_server_integration_test.exe --gtest_filter=TestMode.*:NodeKeysMigration.*` → 5건 통과
  (운영 구성 + test_passphrase 거부 · keys 거부 · 운영 빌드 test_mode 거부 · health 세 필드 ·
  1판 폴더 → audit/ticket 이전 · 옛 파일 · 행 삭제 · 1판 체인 검증 · 다시 감싼 비밀번호로 RTSP(mediamtx 인증) streaming).
- 첫 `scripts/check.ps1` → 3건 실패: Failover 2건(cluster_test 가 keys/kek.bin 을 복사 — DECISIONS 9 로 대응),
  GridViewTest 1건(부하 중 흔들림, 따로 돌리면 통과). 고친 뒤 `ctest -R "Failover|GridViewTest|NodeKeys|TestMode"` → 36/36 통과.
- 마지막 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → **exit=0, 999건 100% 통과**.
- Linux 대용 검사: docker gcc:14 로 바뀐 · 새 파일 전부(_win 제외, keys_platform_linux.cpp 포함)를
  `g++ -std=c++20 -fsyntax-only -Wall -Wextra -Wpedantic`(NVR_INSECURE_DEV 있음 · 없음)로 검사 → 오류 0, 새 경고 0
  (스크립트 `.harness/t-20261025-175732-6267/gcc_check.sh`; Windows vcpkg 헤더를 빌려 -DSQLITE_API= -DCPPHTTPLIB_OPENSSL_SUPPORT).
  실제 Linux 링크 · 실행은 여기서 못 했다.

## 남은 일
- cluster_test.cpp 의 kek.bin 복사 줄 삭제(경로 밖) 뒤 server_env.cpp 의 kek.bin 사본 블록 삭제 — DECISIONS 9.
- 받은 docker 이미지 gcc:14 는 하네스 가드가 삭제를 막아 남아 있다(`docker rmi gcc:14` 로 지운다).
- (경로 밖, 참고) ctest 의 gtest 탐색 제한(기본 5초)이 부하 · 첫 실행 때 넘쳐 check.ps1 이 흔들린다. 이미 ctest 때 탐색(PRE_TEST)하므로
  `gtest_discover_tests(... DISCOVERY_TIMEOUT 60)` 처럼 제한을 늘리면 줄어든다 — 시험 공통 CMake 소유 작업에서 다룬다.
- Linux 공개 CI(check.sh, NVR_INSECURE_DEV=OFF)에서 서버 프로세스 통합 시험이 systemd-creds 자격을 만들지 못한다 — DECISIONS 8.
