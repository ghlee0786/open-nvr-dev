# RTSP 클라이언트 · RTP 디패킷화 · RTCP · 단계 추적(PRD R3.2 · R3.3 · R3.4, 계약 6)
find_package(asio CONFIG REQUIRED)

nvr_server_module(rtsp
  SOURCES
    rtsp_message.cpp
    auth.cpp
    sdp.cpp
    depacketizer.cpp
    frame_pool.cpp
    rtcp.cpp
    rtsp_client.cpp
  DEPS nvrcore asio::asio
)
