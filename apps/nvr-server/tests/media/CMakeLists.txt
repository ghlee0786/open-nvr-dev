# Media 서버 시험 — allocatePort 로 띄우고 asio 소켓 + nvrcore Decoder 로 받는다.
# 성능 기준 시험(*_perf_test.cpp)은 nvrsrv_media_perf_test 로 따로 묶인다(라벨 perf).
find_package(asio CONFIG REQUIRED)

nvr_server_test(nvrsrv_media_test DEPS nvrsrv_media nvr_playback_synth asio::asio)
