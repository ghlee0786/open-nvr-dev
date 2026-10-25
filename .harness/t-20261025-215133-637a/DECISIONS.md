# 결정 기록 — t-20261025-215133-637a (A1 서버 조립 · 시험 모드 · 노드 키 이전 + 운영 훅 자리)

## 1. 1판 데이터 폴더의 keys.db node_id 가 nvr.db 노드 UUID 와 다를 때
- options: (a) KeyStore::open 이 그대로 거부(1판 폴더는 못 연다) · (b) nvr.db 의 node.uuid 를 keys.db 값으로 바꾼다 · (c) 1판 옛 어댑터 표지(keys/kek.bin)가 있을 때만 KeyStore 를 keys.db 의 node_id 로 연다
- chosen: (c) — `app::keyStoreNodeUuid`
- why: 1판(옛 openOrCreate)은 keys.db node_id 를 따로 무작위로 만들었고 KEK AAD("nvr-kek/2/<node_id>/…")에 들어가 바꿀 수 없다. (b) 는 TLS 키 AAD · .nvb 헤더의 노드 id 를 깨뜨린다. (a) 는 "1판 audit.key 이전" 완료 기준을 못 맞춘다. 표지가 없으면 여전히 거부해 다른 노드의 keys 폴더를 잘못 여는 일을 막는다. (pattern: follow-recommended)
- effect: 1판 폴더는 계속 keys.db 의 id 로 열린다. 없애려면 keyStoreNodeUuid 의 kek.bin 분기를 지운다(그러면 1판 폴더는 시작 거부).

## 2. 이벤트 저장소(EventIndex) 배선 방법
- options: (a) server.cpp 에서 EventIndex::open(events.db) 를 따로 연다 · (b) RecIndex 가 연 `index->events()` 를 함께 쓴다
- chosen: (b)
- why: 재생 라우트(playback)가 `index.events()` 로 같은 events.db 를 보므로 따로 열면 한 파일에 연결이 둘 생긴다. RouteContext.events · 수집 관리자 · ClockMonitor 의 system.clock_unsynced 가 모두 같은 인스턴스를 쓴다. (pattern: reuse)
- effect: playback 이 RecIndex 대신 EventIndex& 를 받게 바뀌면 server.cpp 에서 EventIndex::open 으로 바꾸면 된다.

## 3. 감사 로그 저장 위치(nvr.db 옛 표 vs audit.db)
- options: (a) 감사 키만 node_keys.audit 로 바꾸고 AuditLog(Database&, key)(nvr.db) 를 그대로 둔다 · (b) 이 카드에서 AuditLog::open(audit.db) 로 옮긴다
- chosen: (a)
- why: A1 의 할 일은 loadAuditKey → node_keys.audit 이전이다. audit.db 분리 배선은 U5 범위이고 기존 감사 통합 시험이 nvr.db 경로를 본다. 범위를 넓히면 다른 카드와 겹친다.
- effect: audit.db 로 옮길 때 server.cpp 의 AuditLog 생성 한 줄을 AuditLog::open(data/audit.db, key, opts) 로 바꾼다.

## 4. 시험 모드 거부를 어느 명령에 적용하나
- options: (a) 모든 명령 · (b) 키를 여는 명령(서버 · keys · --gen-cert · --import-cert)만, --doctor · --install-service · --uninstall-service 는 제외
- chosen: (b)
- why: 계약 5 의 --doctor 는 금지 설정(test_mode · test_passphrase)을 "실패 항목"으로 보여 줘야 하므로 먼저 거부하면 진단이 안 된다. 서비스 등록 · 해제는 키를 열지 않는다. (pattern: follow-recommended)
- effect: main.cpp 의 testModeRefusal 호출 위치만 옮기면 바뀐다.

## 5. test-passphrase 의 입력 경로
- options: (a) PRD 표대로 설정 · 환경 변수 NVR_TEST_PASSPHRASE · 표준 입력 · (b) 설정 key_store.test_passphrase 만
- chosen: (b), PRD 표를 같은 커밋에서 고쳤다
- why: 계약 3 이 설정 키만 정했고, 목표가 패스프레이즈 경로(환경 변수 · 대화형 입력)를 지우라고 한다.
- effect: 다시 필요하면 config.cpp 에서 key_store.test_passphrase 가 비었을 때만 환경 변수를 읽게 더한다.

## 6. 플랫폼 코드 위치
- options: (a) node_keys.cpp · keys_command.cpp 안의 #ifdef _WIN32 · (b) keys_platform.h + keys_platform_win.cpp · keys_platform_linux.cpp
- chosen: (b)
- why: 계약 공통 규칙 — #ifdef _WIN32 는 *_win.cpp · *_linux.cpp 에만. 공급자 이름 · 공급자 생성 · 로컬 관리자 확인 · 콘솔 비밀 입력을 그 파일로 모았다. (main.cpp 의 기존 SetConsoleCtrlHandler #ifdef 는 그대로 두었다.)
- effect: 다른 플랫폼을 더할 때 keys_platform_<os>.cpp 하나만 더한다.

## 7. 통합 시험이 1판 폴더를 만드는 방법(시험 링크)
- options: (a) 통합 시험에서 서버를 한 번 띄워 만든 뒤 sqlite 로 고친다 · (b) 통합 시험 실행 파일이 nvrsrv_app 을 링크해 1판 서버와 같은 API 로 만든다
- chosen: (b) — apps/nvr-server/CMakeLists.txt 에 `target_link_libraries(nvr_server_integration_test PRIVATE nvrsrv_app)` 한 줄
- why: 1판 체인(옛 감사 키로 쓴 행)은 서버를 먼저 띄우면 만들 수 없다(서버가 새 감사 키로 먼저 쓴다). apps/nvr-server/tests/integration/CMakeLists.txt 는 이 작업의 경로 밖이라 위 파일에서 링크했다.
- effect: 통합 시험 실행 파일 링크가 조금 커진다. 원하면 node_keys_test.cpp 를 tests/app 으로 옮기고 server_env.cpp 를 SOURCES 로 묶어 이 줄을 지운다.

## 8. 시험 모드가 없는 Linux 빌드(check.sh)의 통합 시험 — 다른 곳에서 바꿔야 할 것
- options: (a) 그대로 둔다(계약 3: 개발 빌드가 아니면 testKeyStoreConfig() 는 {} → systemd-creds) · (b) 시험을 건너뛴다 · (c) 검사 스크립트를 개발 빌드(NVR_INSECURE_DEV=ON)로 구성한다
- chosen: (a) + node_keys 통합 시험만 그 환경에서 GTEST_SKIP
- why: 계약 3 이 정한 대로다. 그런데 scripts/check.sh(공개 CI Linux)는 NVR_INSECURE_DEV 를 켜지 않으므로 Linux 에서 ServerProcess 로 서버를 띄우는 통합 시험은 systemd-creds 자격(/etc/credstore.encrypted, root)을 만들지 못해 실패할 것이다. scripts/ · CI 는 이 작업의 경로 밖이다.
- effect: **바꿔야 할 곳**: scripts/check.sh(와 필요하면 check.ps1)의 구성에 `-DNVR_INSECURE_DEV=ON` 을 더하거나, apps/nvr-server/tests/integration/CMakeLists.txt 에서 Linux 통합 시험을 개발 빌드에서만 돌리게 한다. Windows 는 DPAPI 로 그대로 돈다(이 작업에서 확인).

## 9. 1판처럼 keys/kek.bin 을 다른 노드로 복사하는 기존 이중화 시험(cluster_test.cpp)
- options: (a) 서버가 1판 호환 kek.bin 을 계속 쓴다 · (b) 시험 도우미(server_env.cpp 의 ServerProcess::start)가 활성 kek-<id>.bin 사본을 keys/kek.bin 으로 둔다 · (c) cluster_test.cpp 의 복사 줄을 지운다
- chosen: (b)
- why: (c) 가 맞지만 cluster_test.cpp 는 이 작업의 경로 밖이다. (a) 는 운영 데이터 폴더에 1판 파일을 되살린다(PRD R1.5 — 노드마다 KEK, 노드 사이 KEK 복사 없음). 복사된 kek.bin 은 새 서버가 읽지 않으므로(B 는 자기 KEK 를 만든다) 시험의 뜻(카메라 · 사용자 복제 · 승격)은 그대로다. 그 시험은 비밀번호 없는 카메라만 쓴다.
- effect: **바꿔야 할 곳**: apps/nvr-server/tests/integration/cluster_test.cpp 43~44행(`fs::create_directories(b_/keys)` · `fs::copy_file(a/kek.bin, b/kek.bin)`)과 28행 주석을 지운다. 그 뒤 server_env.cpp 의 kek.bin 사본 블록을 지운다. 이중화에서 카메라 비밀번호를 쓰려면 CK(node_keys.config) 배포(노드 간 mTLS, H 카드)가 필요하다.

## 10. 시험 실행 방법(사용자 추가 지시 — 시험 exe 직접 실행 금지)
- options: (a) 시험 exe 를 직접 실행 · (b) ctest -R 로만 실행(DLL 경로 · offscreen 설정)
- chosen: (b)
- why: 사용자 지시 — 직접 실행하면 Qt · FFmpeg DLL 을 못 찾아 오류 창이 떠 프로세스가 멈춘다. 코드 변경은 없다(서버 시험이 띄우는 것은 nvr-server 자식 프로세스뿐).
- effect: 앞서 직접 실행한 단위 · 통합 시험 22건을 ctest -R 로 다시 돌려 통과를 확인했다(PLAN 검증 절).

## 11. 두 번째 시도(t-20261025-215133-637a)에서 앞 시도의 구현을 그대로 다시 쓸지
- options: (a) 앞 시도(커밋 34b8488, 통합 브랜치 검사 시간 초과로 되돌림)의 변경을 그대로 다시 적용하고 검증 · (b) 처음부터 다시 구현
- chosen: (a)
- why: 앞 시도는 자기 작업트리에서 check.ps1 exit 0(999건)이었고, 실패 사유는 "timed out" 이다. factory 기록(log.jsonl)에서 카드 없이 돈 기준선(baseline)도 실패(pass 0 · fail 1)였으므로 시간 초과는 동시에 도는 여러 작업트리의 부하 · 새 빌드 시간 탓으로 본다. 새 시험의 대기는 모두 조건 대기이고 NTP 기본값은 비어 있어 망을 기다리지 않는다. (pattern: reuse · speed)
- effect: 구현 내용은 앞 시도와 같다. 이번 작업트리에서 check.ps1 을 다시 돌려 exit 0(999건, 13분 31초)을 확인했고, 앞 두 번은 nvrcore_test 의 gtest 탐색 5초 제한 초과(경로 밖, 부하 흔들림)였다 — PLAN 검증 절. 통합 브랜치에서 또 시간 초과가 나면 시험 공통 CMake 의 DISCOVERY_TIMEOUT 을 늘리는 일을 그 경로 소유 작업에 맡긴다.
