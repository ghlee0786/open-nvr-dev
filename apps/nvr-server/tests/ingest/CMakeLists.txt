# 수집 시험 — 시험 카메라(mediamtx + ffmpeg, H.264 · H.265)에 붙어 Recorder 와 함께 녹화 · 라이브 · 재연결 · 인증 실패를 본다.
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_test(nvrsrv_ingest_test
  SOURCES ingest_test.cpp
  DEPS nvrsrv_ingest nvrsrv_record unofficial::sqlite3::sqlite3
)
