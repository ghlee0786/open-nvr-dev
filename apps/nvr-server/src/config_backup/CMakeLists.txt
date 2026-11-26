# 설정 백업 · 복원(인증 기준 대조 V7) — .ncb 봉인(PBKDF2-HMAC-SHA256 → ARIA-256-GCM, kcrypto) · 설정 테이블 되돌리기
find_package(nlohmann_json CONFIG REQUIRED)

nvr_server_module(config_backup
  DEPS nvrsrv_db nvrsrv_common nvrcore kcrypto nvr_buildinfo nlohmann_json::nlohmann_json)
