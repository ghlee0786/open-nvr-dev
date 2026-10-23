# Media 서버 시험 — allocatePort 로 띄우고 asio 소켓 + nvrcore Decoder 로 받는다.
find_package(asio CONFIG REQUIRED)

nvr_server_test(nvrsrv_media_test
  SOURCES media_server_test.cpp
  DEPS nvrsrv_media nvr_playback_synth asio::asio)
