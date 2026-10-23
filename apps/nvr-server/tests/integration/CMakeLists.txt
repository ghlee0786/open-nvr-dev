# 종단 통합 시험(완료 기준 4 · 5 · 7) — build/bin 의 nvr-server 를 자식 프로세스로 띄우고 REST · Media 로만 본다.
find_package(asio CONFIG REQUIRED)
find_package(httplib CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_test(nvr_server_integration_test
  SOURCES server_env.cpp e2e_test.cpp permissions_test.cpp cluster_test.cpp
  # nvrsrv_media 는 FRAME 메시지 해석(decodeFrameMessage)에만 쓴다.
  DEPS nvrsrv_media httplib::httplib asio::asio unofficial::sqlite3::sqlite3)
target_compile_definitions(nvr_server_integration_test PRIVATE NVR_SERVER_EXE="$<TARGET_FILE:nvr-server>")
add_dependencies(nvr_server_integration_test nvr-server)
