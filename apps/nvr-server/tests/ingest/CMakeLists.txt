# 수집 시험 — 시험 카메라(mediamtx + ffmpeg, H.264 · H.265)에 붙어 Recorder 와 함께 녹화 · 라이브 · 재연결 · 인증 실패를 본다.
find_package(unofficial-sqlite3 CONFIG REQUIRED)

# nvrsrv_onvif: 카메라 인증 잠금을 RTSP 수집과 PullPoint 구독이 함께 쓰는지(합계 거절 수) 본다.
nvr_server_test(nvrsrv_ingest_test DEPS nvrsrv_ingest nvrsrv_record nvrsrv_onvif nvrtls_testing unofficial::sqlite3::sqlite3)
