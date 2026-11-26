# RTSP 클라이언트 · RTP 디패킷화 · RTCP · 단계 추적(PRD R3.2 · R3.3 · R3.4, 계약 6) · RTSPS(카메라 구간 TLS, V10)
find_package(asio CONFIG REQUIRED)

nvr_server_module(rtsp
  DEPS nvrcore nvrtls asio::asio
)
