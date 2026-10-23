# 녹화기(IDR 정렬 세그먼트 · 암호화 · 인덱스 · span · 복구) · 보존/파기 — PRD R2 · R6, 계약 7
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_module(record
  SOURCES recorder.cpp storage_manager.cpp
  DEPS nvrsrv_db nvrsrv_common nvrstore unofficial::sqlite3::sqlite3
)
