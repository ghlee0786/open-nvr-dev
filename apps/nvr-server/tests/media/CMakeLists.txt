# Media 서버 시험 — allocatePort 로 띄우고 asio 소켓 + nvrcore Decoder 로 받는다.
# 성능 기준 시험(*_perf_test.cpp)은 nvrsrv_media_perf_test 로 따로 묶인다(라벨 perf).
find_package(asio CONFIG REQUIRED)

# SERIAL: 고정 시간 상한(첫 프레임 100 ms · 회수 1초)을 재는 시험 — ctest -j 의 다른 시험과 겹치지 않게 혼자 돈다.
nvr_server_test(nvrsrv_media_test DEPS nvrsrv_media nvr_playback_synth asio::asio
  SERIAL "MediaServerTest.PrefetchPlayFirstFrameWithin100ms:MediaRevokeTest.LiveRemovalRevokesOnlyThatStreamWithinOneSecond")
# 네트워크 시험 묶음(라벨 net) — scripts/check-parallel.ps1
set_property(DIRECTORY PROPERTY LABELS net)
