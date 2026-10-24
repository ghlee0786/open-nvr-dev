# Media 서버 시험 — allocatePort 로 띄우고 asio 소켓 + nvrcore Decoder 로 받는다.
find_package(asio CONFIG REQUIRED)

nvr_server_test(nvrsrv_media_test
  SOURCES media_server_test.cpp
  DEPS nvrsrv_media nvr_playback_synth asio::asio)

# 성능 기준 시험 — 라벨 perf(기본 검사에서 빠진다) · RUN_SERIAL(다른 시험과 겹쳐 재지 않는다).
# nvr_server_test 는 시험 속성을 받지 않으므로 같은 구성을 여기서 직접 한다.
add_executable(nvrsrv_media_perf_test media_perf_test.cpp)
target_link_libraries(nvrsrv_media_perf_test PRIVATE GTest::gtest_main nvr_test_support
  nvrsrv_media nvr_playback_synth asio::asio)
target_compile_definitions(nvrsrv_media_perf_test PRIVATE NVR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
gtest_discover_tests(nvrsrv_media_perf_test DISCOVERY_MODE PRE_TEST
  PROPERTIES TIMEOUT 300 LABELS perf RUN_SERIAL TRUE)
