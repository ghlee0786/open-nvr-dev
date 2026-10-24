# PLAN — c08 U5 · U6 감사 카탈로그 · audit.db · 용량 · 체인 무결성 · 검증 API

## 목표
작업 목록 U5 · U6 중 이 카드 범위(소유 파일: auth/audit_log.*, api/routes_audit.cpp, api/api_server.*,
tests/auth/audit_*_test.cpp, tests/integration/audit_test.cpp).

## 진행
- [ ] audit_log.h/.cpp — AuditLog::open(audit.db, PRD 스키마) · write(AuditEvent) · 옛 API [[deprecated]] 어댑터
- [ ] access.denied 60초 묶음(AuditLog::denied) · api_server 403/423 경로 · auditFull → 503 audit_full
- [ ] 용량 감시 70/90/100% 리스너 · 예약 영역 · 보관 정리 · audit_inspections
- [ ] U6 genesis · seq 빈틈 · 체크포인트(1,000행 · 10분) · setCheckpointSink · syslog 형식 · audit.checkpoint · verify
- [ ] routes_audit.cpp — GET /audit(필터 · audit.view) · /audit/export · /audit/verify · /audit/inspections · /audit/capacity
- [ ] 시험 — tests/auth/audit_*_test.cpp, tests/integration/audit_test.cpp
- [ ] scripts/check.ps1

## 코드 위치
(작성 중)

## 검증
(작성 중)
