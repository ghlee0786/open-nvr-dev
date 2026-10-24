# RTSP 클라이언트 시험 — 단위(파서 · 인증 · SDP · 디패킷화 · RTCP) + 시험 카메라(mediamtx + ffmpeg)
nvr_server_test(nvr_rtsp_test
  SOURCES
    rtsp_message_test.cpp
    auth_test.cpp
    sdp_test.cpp
    depacketizer_test.cpp
    rtcp_test.cpp
    rtsp_client_test.cpp
    rtsp_client_fake_test.cpp
  DEPS nvrsrv_rtsp
)

# 성능 기준 시험 — 라벨 perf(기본 검사에서 빠진다) · RUN_SERIAL(다른 시험과 겹쳐 재지 않는다).
# nvr_server_test 는 시험 속성을 받지 않으므로 같은 구성을 여기서 직접 한다.
add_executable(nvr_rtsp_perf_test rtsp_perf_test.cpp)
target_link_libraries(nvr_rtsp_perf_test PRIVATE GTest::gtest_main nvr_test_support nvrsrv_rtsp)
target_compile_definitions(nvr_rtsp_perf_test PRIVATE NVR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
gtest_discover_tests(nvr_rtsp_perf_test DISCOVERY_MODE PRE_TEST
  PROPERTIES TIMEOUT 300 LABELS perf RUN_SERIAL TRUE)
