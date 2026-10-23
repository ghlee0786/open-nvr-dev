# nvr.db — SQLite 연결 · 마이그레이션 · oplog · 저장소(계약 5)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

nvr_server_module(db
  SOURCES database.cpp repos.cpp
  DEPS nvrcore nlohmann_json::nlohmann_json unofficial::sqlite3::sqlite3)
