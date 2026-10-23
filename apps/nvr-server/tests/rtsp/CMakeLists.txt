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
