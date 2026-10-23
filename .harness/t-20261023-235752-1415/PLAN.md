# PLAN — c10: nvr-server 실행 파일 조립 + 종단 통합 시험

## 목표
`apps/nvr-server/src/app` 에서 실행 파일 `nvr-server` 를 정의하고(모든 `nvrsrv_*` 링크) 계약 10 대로 조립한다.
`apps/nvr-server/tests/integration` 에 완료 기준 4(H.264 · H.265 종단) · 5(권한) · 7(2프로세스 이중화) 시험을 둔다.
기준: `scripts/check.ps1` 통과(전체 ctest).

계약 원문은 factory run 의 `plan.contracts` 에 있다(`.git/harness/factory/f-20261023-213639-5880/run.json` — 계약 10: 설정 키 ·
파일 위치 · 패스프레이즈 순서 · health 형식). PRD 는 `docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md`(R7 · R12 · R13 · R14).

## 진행
- [x] `src/app/CMakeLists.txt` — `add_executable(nvr-server …)`, nvrsrv_* 전부 + nvrstore · nvrcore · kcrypto 링크(build/bin/<Config>)
- [x] `src/app/config.{h,cpp}` — R14 + 계약 10 키 해석, 상대 경로는 설정 파일 폴더 기준
- [x] `src/app/main.cpp` — `--config`, log init → kc_init(실패면 1) → 패스프레이즈(설정 → NVR_KEK_PASSPHRASE → 에코 끈 대화형) → runServer, SIGINT · SIGTERM
- [x] `src/app/server.{h,cpp}` — 조립과 수명(아래 "구조")
- [x] `tests/integration` — `nvr_server_integration_test`(server_env · e2e · permissions · cluster)
- [x] Ctrl+C 정상 종료 수동 확인(아래 "검증")
- [x] check.ps1 전체 — 결과는 아래 "검증"

## 구조(server.cpp)
1. `<data_dir>/keys/kek.bin` 으로 `KeyStore::openOrCreate` → `KeyStoreSecretBox`(ISecretBox: wrap/unwrap)
2. `nvr.db` · `recindex.db` · `KeyRing` · `AuthService(password_iterations)` · `PermissionEvaluator` ·
   `AuditLog(audit_key = <data_dir>/keys/audit.key 를 KEK 로 푼 32B, 없으면 kc_random 으로 만들어 감싸 저장)`
3. `ApiServer` → `ClusterService`(라우트 등록 · 쓰기 가드) → `registerCoreRoutes(cluster_nodes = cluster.nodes)`
4. `OnvifManager` + `onvif::registerRoutes`, `CameraSessionManager`(secrets · live_linger_s) + `ingest::registerRoutes`
5. `Recorder`(volumes, node = nvr.db 의 cluster_state "node.uuid") · `StorageManager` · `LiveHub(sessions)`; sinks = Recorder · LiveHub
6. `DbTicketKeys` · `DbLadderSource` · `MediaServer` · `registerEndpointRoutes` · `playback::registerRoutes` · `GET /api/v1/system/health`
7. 시작 순서: recorder.start → cluster.start → (active 면 bootstrapAdmin · onvif.startupCheck) → api.start → media.start →
   setRecordingAllowed → sessions.start. **REST 를 역할 결정 · admin 생성 뒤에 연다** — 첫 하트비트가 죽은 피어를
   기다리는 1~2초 동안 들어온 로그인이 실패하던 문제(시험에서 발견)를 막는다.
8. 주 루프(0.2초): cameras 변경 통지 → setRecordingAllowed(=reconcile) + (active 면) onvif_url 있고 probe_state 빈 카메라 probeAsync,
   역할 변경 → 녹화 허용 갱신 + (active 가 되면) bootstrapAdmin · startupCheck, 60초마다 StorageManager::enforce, 로그 flush.
   통지 콜백은 표시만 하고 처리는 주 루프에서 한다(콜백 스레드에서 DB · 수집 잠금을 잡지 않게).
9. 종료: api.stop → media.stop → sessions.stop → recorder.stop → cluster.stop → unsubscribe.

## 시험(apps/nvr-server/tests/integration)
- `server_env.{h,cpp}`: `ServerProcess`(TempDir 에 설정 작성 · `Process` 로 `NVR_SERVER_EXE=$<TARGET_FILE:nvr-server>` 실행 ·
  토큰 없는 health 가 401 이면 준비됨 · 반복 수 1000 · 포트 allocatePort), `http()`, `MediaClient`, `frameOf()`
- `e2e_test.cpp` `Codecs/EndToEnd.*/h264|h265`: TestCamera → 서버 → admin → POST 카메라(main/sub, segment 4초) →
  diagnostics record STREAMING · 로그 JSON 단계 줄(record · live) → OPEN_LIVE(sub) key 로 시작 → live 채널도 streaming →
  14초 이상 · 세그먼트 2개 이상 → recindex.db(읽기 전용 sqlite) IDR 정렬(첫 keyframe ts = start_us) · ≥4초 · 연속 · span 1개 →
  timeline span · calendar rec=true · events camera.online → 재생 1x(비키 포함 · 시각 증가) · seek(display_from_us, key ≤ seek) ·
  8x(전부 KEY) · −8(전부 KEY · 내림차순) → health
- `permissions_test.cpp`: 지역 본관동 > 정문, 별관 · 카메라 A(정문, 실제) B(본관동) C(별관) · 프로파일(본관동 allow LIVE|PLAYBACK,
  B deny PLAYBACK, playback_limit_hours=1) → REST(목록 A=3 · B=1 · C 없음, timeline 403 · 필터, calendar 403) ·
  Media(OPEN_PLAYBACK B·C forbidden, A 2시간 전 playback_limit, OPEN_LIVE C forbidden, A 허용)
- `cluster_test.cpp`: A(primary) · B(standby) 프로세스, kek.bin 복사, 증인 = 시험의 TCP 리스너 →
  A 에 만든 지역 · 카메라 · 사용자가 B 로 복제(B 로그인) · 로그인 응답 nodes 2개와 역할 · B 쓰기 503 →
  A kill → B heartbeat active · epoch 2 · health · B 쓰기 201. 증인 없는 경우 12초 동안 standby 유지 · 쓰기 503.

## 검증(이 세션에서 돌린 명령과 결과)
- `cmake --build build/check --config Release --target nvr_server_integration_test` — 경고 0, 성공
- `build/check/bin/Release/nvr_server_integration_test.exe` — 5개 통과(63초: e2e h264 18.3초 · h265 18.7초 ·
  권한 2.6초 · 이중화 8.9초 · 증인 없음 14.6초)
- 수동: 설정 파일로 띄워 로그인 · health → `{"cameras":0,"epoch":1,"kcrypto_state":"APPROVED","recording":0,"role":"active"}`
- 수동: 백그라운드로 띄운 서버에 GenerateConsoleCtrlEvent(CTRL_C) → 로그에 `server.stop` 후 종료(처음엔 Ctrl+C 무시 속성을
  물려받아 멈추지 않았고, `SetConsoleCtrlHandler(nullptr, FALSE)` 로 고쳤다)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` — 종료 코드 0, 경고 C 0건,
  `100% tests passed, 0 tests failed out of 297`(비활성 2개는 기존 것), ctest 231.8초. 새 시험 5개 포함
  (Permissions 2.5초 · Failover 9.2초 / 14.3초 · EndToEnd h264 18.6초 / h265 18.7초)
  (중지로 표시된 백그라운드 작업은 check.log 를 지켜보던 `tail -f` 모니터였고, check.ps1 자체는 끝까지 돌았다 — 로그 끝을 다시 읽어 확인)
- 그 뒤 server.cpp 에서 쓰지 않는 include 하나를 지우고 `nvr-server` 를 다시 빌드 — 경고 없이 성공

## 남은 일 · 참고
- dual_record 를 카메라별로 정확히 하려면 ingest 변경이 필요하다(DECISIONS 1).
- Windows 서비스 등록은 범위 밖.
- Ctrl+C 는 자동 시험이 없다(시험 지원 `Process` 에 시그널 보내기가 없고 그 폴더는 이 카드 소유가 아니다).
