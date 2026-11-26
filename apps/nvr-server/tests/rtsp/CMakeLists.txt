# RTSP 클라이언트 시험 — 단위(파서 · 인증 · SDP · 디패킷화 · RTCP) + 시험 카메라(mediamtx + ffmpeg) + RTSPS 가짜 카메라(시험 PKI)
# 성능 기준 시험(*_perf_test.cpp)은 nvr_rtsp_perf_test 로 따로 묶인다(라벨 perf).
nvr_server_test(nvr_rtsp_test DEPS nvrsrv_rtsp nvrtls_testing)
# 네트워크 시험 묶음(라벨 net) — scripts/check-parallel.ps1
set_property(DIRECTORY PROPERTY LABELS net)
