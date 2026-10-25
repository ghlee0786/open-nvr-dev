# 관리(설정) 이중화 — 하트비트 · 임대 · 증인 · 승격 · 펜싱 · oplog 복제 · 스냅숏 재동기(계약 9, PRD R7.1 · R7.2)
find_package(asio CONFIG REQUIRED)
find_package(httplib CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_module(cluster
  DEPS nvrsrv_db nvrsrv_api httplib::httplib asio::asio unofficial::sqlite3::sqlite3)
