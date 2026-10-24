# DECISIONS — c08 U5 · U6

## 1. 서버(server.cpp)가 아직 옛 생성자(nvr.db audit 표)를 쓴다 — 새 audit.db 로 옮기는 배선을 누가 하나
- options: ① server.cpp 를 고쳐 `AuditLog::open(data_dir/"audit.db", key, options)` 로 바꾼다 ② 이 카드는 API 만 내고 옛 생성자를 [[deprecated]] 어댑터로 남겨 서버가 그대로 돌게 둔다
- chosen: ②
- why: server.cpp · route_context.h · routes_auth.cpp 는 이 카드의 소유 파일이 아니다(서버 조립 카드가 가진다). 옛 생성자 경로는 옛 표에 쓰고 verify · list · exportCsv · denied 도 그 표로 답하므로 서버 · 통합 시험이 그대로 돈다.
- effect: 서버 조립 카드가 server.cpp 에서 `auth::AuditLog::open(cfg.data_dir / "audit.db", key, {node_id, max_mb<<20, retention_days, …, epoch})` 로 바꾸고 `setCheckpointSink("peer", …)` 를 붙이면 용량 · 체크포인트 · 점검 기록이 켜진다. 옛 경로에서는 `inspections` 가 runtime_error(500), `capacity` 는 0, `checkpoint` 는 nullopt 다.

## 2. "100% 에서 설정 변경 503" 을 HTTP 수준으로 시험할 곳
- options: ① tests/api(ApiServer 직접) ② 통합 시험(실서버) ③ tests/auth 단위 시험(auditFull · write 거절)
- chosen: ③ + ApiServer 의 처리(`setAudit` → 비 GET 요청을 503 audit_full)는 코드로만 둔다
- why: tests/auth 실행 파일은 nvrsrv_auth 만 링크해 ApiServer 를 쓸 수 없고(CMakeLists 소유 밖), tests/api 는 소유 밖이며, 실서버는 1번 때문에 옛 표를 써서 가득 찰 수 없다.
- effect: 서버가 audit.db 로 옮긴 뒤 tests/api 나 통합 시험에 "작은 audit.max_mb 로 채운 뒤 PUT 설정 → 503 audit_full" 을 더하면 된다.

## 3. syslog(TLS) 전송의 범위
- options: ① 이 파일에서 TLS 소켓까지 연다 ② RFC 5424 메시지 + RFC 5425 octet-counting 틀까지 만들고 TLS 연결은 `Transport` 함수로 받는다
- chosen: ②
- why: TLS 연결은 libs/nvrtls 를 쓰는 서버 조립 쪽이 설정(syslog 주소 · CA)과 함께 갖는 것이 맞고, nvrsrv_auth 는 nvrtls 를 링크하지 않는다(CMakeLists 소유 밖).
- effect: 붙일 때 `setCheckpointSink("syslog", std::make_shared<SyslogCheckpointSink>(host, tls_send))`.

## 4. access.denied 묶음의 모양
- options: ① 60초 창의 첫 거부를 바로 한 행, 나머지는 창이 끝날 때 횟수 행 ② 창이 끝날 때 한 행만
- chosen: ①
- why: 첫 거부가 늦게 보이면 조사에 불리하다. 창 안의 반복은 detail.count · from_us · to_us 로 한 행에 묶는다.
- effect: `kDeniedWindowUs` 와 `AuditLog::denied/flushDenied` 에서 바꾼다.

## 5. 체크포인트가 덮는 범위
- options: ① 체크포인트 직전 행까지 ② audit.checkpoint 행을 먼저 쓰고 그 행까지
- chosen: ②
- why: ① 이면 체크포인트 뒤 끝 1행(체크포인트 행 자신) 삭제를 잡지 못한다.
- effect: `AuditLog::checkpoint()`.
