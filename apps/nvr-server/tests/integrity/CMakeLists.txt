# 무결성 시험 — 설정 MAC(ConfigMacGuard: 시동 대조 · 자기 쓰기 갱신 · 직접 고침 탐지 · 파일 · 키) ·
# IntegrityMonitor(가짜 설치 폴더를 apps/nvr-sign 개발 키로 서명해 시동 판정 · 운영 중 실패 · 쓰기 제한)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_test(nvrsrv_integrity_test DEPS nvrsrv_integrity unofficial::sqlite3::sqlite3)
target_compile_definitions(nvrsrv_integrity_test PRIVATE
  NVR_SIGN_EXE="$<TARGET_FILE:nvr-sign>"
  NVR_TEST_DLL_FILE="$<TARGET_FILE:kcrypto>"
  NVR_DEV_SIGNING_KEY="${CMAKE_SOURCE_DIR}/apps/nvr-sign/testdata/dev_signing_key.hex")
add_dependencies(nvrsrv_integrity_test nvr-sign)
