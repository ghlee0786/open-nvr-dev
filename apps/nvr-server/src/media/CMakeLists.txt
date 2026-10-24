# Media 프로토콜 서버(계약 8, PRD R13 · R18) · 미디어 티켓 · media-endpoint REST(R19.5 · R19.9) — asio TCP, 자체 스레드
find_package(asio CONFIG REQUIRED)

nvr_server_module(media
  DEPS nvrsrv_api nvrsrv_auth nvrsrv_live nvrsrv_playback kcrypto asio::asio)
