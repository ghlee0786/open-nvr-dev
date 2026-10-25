# 무결성 시험 — 설정 MAC(ConfigMacGuard: 시동 대조 · 자기 쓰기 갱신 · 직접 고침 탐지 · 파일 · 키)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_test(nvrsrv_integrity_test DEPS nvrsrv_integrity unofficial::sqlite3::sqlite3)
