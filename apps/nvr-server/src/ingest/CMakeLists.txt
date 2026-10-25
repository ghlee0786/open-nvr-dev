# 카메라 세션 관리자(녹화 · 라이브 채널 · 재연결 · 백오프 · diagnostics) — PRD R3.1 · R3.3 · R3.4 · R20.2(세션 예산), 계약 7
find_package(asio CONFIG REQUIRED)

nvr_server_module(ingest
  DEPS nvrsrv_rtsp nvrsrv_live nvrsrv_db nvrsrv_api nvrsrv_common nvrstore kcrypto asio::asio
)
