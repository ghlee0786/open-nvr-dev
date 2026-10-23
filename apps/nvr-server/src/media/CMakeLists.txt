# Media 프로토콜 서버(계약 8, PRD R13) — asio TCP, 자체 스레드
find_package(asio CONFIG REQUIRED)

nvr_server_module(media
  SOURCES media_server.cpp
  DEPS nvrsrv_auth nvrsrv_live nvrsrv_playback asio::asio)
