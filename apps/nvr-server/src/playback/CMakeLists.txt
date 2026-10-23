# 재생 엔진(배속 · seek · 역재생 · 동기) · 타임라인/달력/이벤트 REST(계약 8, PRD R4 · R12)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_module(playback
  SOURCES playback_session.cpp routes.cpp
  DEPS nvrsrv_api nvrsrv_auth nvrstore unofficial::sqlite3::sqlite3)
