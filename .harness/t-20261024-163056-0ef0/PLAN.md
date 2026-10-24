# PLAN — T2: REST TLS 7443 · 요청 상한 · 오류 형식 · 피어 CA

명세: `docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md` T2, PRD 의 REST 오류 형식 · 오류 코드 표 · 전송 보호 · 요청 상한 · 설정 절.
출발점: `git diff main...harness/t-20261024-112115-de86 -- . ":!.harness"`(CMakeLists 제외)를 그대로 적용(충돌 없음, server.cpp 만 줄 위치 차이).
앞선 시도의 기록: `git show harness/t-20261024-112115-de86:.harness/t-20261024-112115-de86/{PLAN,DECISIONS,BLOCKED}.md`.

## 목표
- `httplib::SSLServer`(setup_ssl_ctx_callback = TlsProvider::configureServer), 평문은 NVR_INSECURE_DEV 일 때만(7080).
- 본문 1 MiB(413) · 읽기 30초(408) · 헤더 16 KiB(431) · IP 별 동시 64.
- `codeForStatus` · `sendError` 를 오류 코드 표로 + `details`.
- 설정 `api_port` 7443 · `peer_port` 7444 · `tls{enabled, ca, allow_tls13}` · `live.gop_cache_max_ms`. TLS 끈 설정은 NVR_INSECURE_DEV 아니면 거부.
- `self_url` `https://…:7443`, `media_url` `tls://…:7081`.
- `nvr-server --gen-cert` · `--import-cert` → nvrtls CertStore(키는 서버 KEK 로 감쌈).
- **막혔던 것**: 피어 REST(https) 인증서 검증 — `ClusterConfig::ca_pem` + `client()` 의 `load_ca_cert_store`, server.cpp 가 `tls.ca` 를 읽어 넘김.

## 진행
- [x] 앞선 diff 적용(api_server · config · main · server · endpoint_routes · dto · 시험들)
- [x] 주석의 내부 문서 참조(PRD · R 번호 · 카드 번호) 제거, 시험 이름 `ErrorCodesAreFromTheErrorTable` 로
- [x] cluster_service: `ca_pem` 필드 · `client()`/`getJson()` 에 CA, 모든 피어 · 증인 호출에 `cfg_.ca_pem`
- [x] server.cpp: `cc.ca_pem = readFile(cfg.tls.ca)`(임시 경로라는 주석)
- [x] 시험 인증서: `nvrtls_testing` 이 시험 대상에 링크돼 있지 않아(CMakeLists 는 소유 밖) 대체 — DECISIONS 9
  - api_test: `CertStore::selfSign`(nvrsrv_api 가 nvrtls 를 링크)
  - integration: `server_env.cpp` 의 `testCert()` 가 OpenSSL 로 자체 서명 P-256(SAN localhost · 127.0.0.1)을 만든다
  - rest_tls_test 의 rawTls 는 TlsProvider 대신 `asio::ssl::context` + `load_verify_file`
- [x] 빌드 · 대상 시험 통과(아래)
- [x] 전체 `scripts/check.ps1` → 종료 0, 658/658 통과(Disabled 4건은 원래 꺼져 있음)

## 코드 위치
- `apps/nvr-server/src/api/api_server.{h,cpp}` — TLS · 상한 · 오류 형식 · IP 별 연결 상한
- `apps/nvr-server/src/app/{config,server,main}.*` — 설정 · 조립 · 인증서 명령
- `apps/nvr-server/src/cluster/cluster_service.{h,cpp}` — 피어 CA
- `libs/nvrcore/{include/nvrcore/dto.h,src/dto.cpp,tests/dto_test.cpp}` — `errorJson(details)` · `kErrorCodes` · `isErrorCode`
- `apps/nvr-server/tests/integration/{server_env.*,rest_tls_test.cpp,cluster_test.cpp}`, `apps/nvr-server/tests/api/api_test.cpp`

## 확인한 것(명령 · 결과)
- 빌드: `powershell -File .harness/t-20261024-163056-0ef0/build.ps1 [-Target <대상>]`(check.ps1 과 같은 구성 · Release) → 종료 0.
- `build\check\bin\Release\nvrsrv_api_test.exe` → 10/10 통과(`ApiServerTls.LimitsConcurrentConnectionsPerIp` 포함).
- `build\check\bin\Release\nvrcore_test.exe --gtest_filter=Dto.*` → 6/6 통과.
- `build\check\bin\Release\nvr_server_integration_test.exe` → 9/9 통과
  (RestTls 4 · Failover 2(HTTPS 피어 + tls.ca) · Permissions · EndToEnd h264/h265).

## 남은 일
- 노드 간 통신이 7444 상호 인증 TLS 로 옮겨 가면 `ClusterConfig::ca_pem` · `tls.ca` 읽기를 지운다(그 카드).
- Media 리스너 TLS 는 별도 카드. `live.gop_cache_max_ms` 는 설정에만 읽어 둔다(LiveHub 배선은 그 기능 카드).
- 시험 대상에 `nvrtls_testing` 이 링크되면 `testCert()` 를 `makePki` 로 바꿀 수 있다(선택).
