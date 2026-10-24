# PLAN — c08 U5 · U6 감사 카탈로그 · audit.db · 용량 · 체인 무결성 · 검증 API

## 목표
작업 목록 U5 · U6 중 이 카드 범위(소유 파일: auth/audit_log.*, api/routes_audit.cpp, api/api_server.*,
tests/auth/audit_*_test.cpp, tests/integration/audit_test.cpp).

## 진행
- [x] audit_log.h/.cpp — `AuditLog::open(audit.db, key, AuditOptions)`(PRD 스키마: audit · audit_checkpoints · audit_inspections,
      WAL · synchronous=FULL) · `write(AuditEvent)` · 옛 생성자 · 옛 write · 옛 list 는 [[deprecated]] 어댑터(nvr.db 옛 표)
- [x] 카탈로그 분류 `auditCategoryOf` · 예약 영역 대상(auth · security · audit 분류 + live.view)
- [x] access.denied 60초 묶음(`AuditLog::denied` · `flushDenied`) · ApiServer `route()` 의 403 · 423 응답에서 남김(`setAudit`)
- [x] 용량 70/90/100% 리스너 · audit.capacity · audit.full 행 · 100% 면 예약 영역(5%)만 · `auditFull()` → ApiServer 가 비 GET 요청 503 audit_full
- [x] 보관 정리(`purge` — 보관 기간이 지났고 외부로 보낸 체크포인트까지의 앞쪽만, audit.purge 행) · audit_inspections
- [x] U6 genesis(HMAC(key, "nvr-audit-genesis" ‖ node_id)) · seq 빈틈 · 체크포인트(1,000행 · 10분, 자기 행 포함) ·
      `setCheckpointSink` · `SyslogCheckpointSink`(RFC 5424 + RFC 5425 틀, TLS 는 Transport) · audit.checkpoint 행(실패도)
- [x] `verify()` — chain ok 와 anchor.ok(최신 외부 체크포인트, 없으면 로컬) 분리, 0행이면 empty:true
- [x] routes_audit.cpp — GET /audit(필터 result · category · target, audit.view 행) · GET /audit/export(CSV, X-Content-SHA256,
      X-NVR-Audit-Checkpoint, audit.export 행) · POST /audit/verify(audit.verify 행) · GET /audit/capacity · GET/POST /audit/inspections
- [x] 시험 — tests/auth/audit_log_test.cpp(19건), tests/integration/audit_test.cpp(2건)
- [x] scripts/check.ps1 (결과는 아래 '검증')

## 코드 위치
- `apps/nvr-server/src/auth/audit_log.{h,cpp}` — 모든 감사 로직. 옛 경로는 `legacy_ != nullptr` 분기.
- `apps/nvr-server/src/api/api_server.{h,cpp}` — `setAudit`, 사전 라우팅의 audit_full 거절, `route()` 의 거부 기록.
- `apps/nvr-server/src/api/routes_audit.cpp` — 감사 라우트. `api.setAudit(d.audit)` 도 여기서 부른다.

## 남은 일(다른 카드)
- server.cpp 가 `AuditLog::open(audit.db)` 로 옮기기 · 피어 체크포인트 싱크(c22) · syslog 설정 배선 — DECISIONS 1 · 3.
- 다른 파일(routes_auth · route_context.h · storage_manager · media · camera 라우트)의 옛 write 호출을 카탈로그 코드 `write(AuditEvent)` 로 — 그 카드들.
- HTTP 수준 "100% 에서 설정 변경 503" 시험 — DECISIONS 2.

## 검증
- `cmake --build build/check --config Release --parallel 2` → 종료 0 (`--parallel` 기본값은 이 PC 에서 컴파일러 힙 부족 C1060 이 나서 2 로 낮췄다 — 코드 문제 아님)
- `build/check/bin/Release/nvrsrv_auth_test.exe` → 37건 통과
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 0, "100% tests passed, 0 tests failed out of 686"
  (AuditLogTest 16건 · AuditSyslogTest · AuditCategoryTest · AuditApi 2건 · 옛 경로 AuthTest.AuditChain* · ApiTest.WritesAreAudited… 포함).
  check 는 10분을 넘게 걸리므로 백그라운드로 긴 상한을 주고 돌린다.
