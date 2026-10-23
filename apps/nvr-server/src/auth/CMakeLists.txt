# 인증 · 세션 · 권한 평가 · 감사(계약 5, PRD R8)
nvr_server_module(auth
  SOURCES auth_service.cpp permissions.cpp audit_log.cpp
  DEPS nvrsrv_db kcrypto)
