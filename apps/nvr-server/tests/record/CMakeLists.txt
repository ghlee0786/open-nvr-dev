# 녹화기 · 보존 시험 — 합성 H.264 프레임(시험 카메라 없이), 임시 nvr.db · recindex.db · KeyStore(반복 1000)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_test(nvrsrv_record_test
  SOURCES recorder_test.cpp storage_manager_test.cpp
  DEPS nvrsrv_record nvrsrv_playback unofficial::sqlite3::sqlite3
)
