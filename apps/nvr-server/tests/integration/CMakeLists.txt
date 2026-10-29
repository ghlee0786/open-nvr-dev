# 종단 통합 시험(완료 기준 4 · 5 · 7) — build/bin 의 nvr-server 를 자식 프로세스로 띄우고 REST · Media 로만 본다.
# 주제마다 <주제>_test.cpp 를 더한다(자동으로 모인다). 공용 도우미는 server_env.{h,cpp}.
find_package(asio CONFIG REQUIRED)
find_package(httplib CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_test(nvr_server_integration_test
  SOURCES server_env.cpp
  DEPS nvrcore httplib::httplib asio::asio unofficial::sqlite3::sqlite3
  # 감사 저장소 시험은 같은 데이터 폴더로 서버를 다시 띄운다 — Linux 의 systemd-creds KWK 는 기계에 하나(/etc/credstore.encrypted)라
  # 함께 도는 다른 시험 서버가 새 KWK 를 만들면 다시 띄울 때 KEK 를 풀지 못한다. 그래서 따로 돈다.
  SERIAL "AuditStore.*")
target_compile_definitions(nvr_server_integration_test PRIVATE NVR_SERVER_EXE="$<TARGET_FILE:nvr-server>")
add_dependencies(nvr_server_integration_test nvr-server)
# 네트워크 시험 묶음(라벨 net) — scripts/check-parallel.ps1 이 슬롯 여러 개로 동시에 돌려 포트 격리를 증명한다.
set_property(DIRECTORY PROPERTY LABELS net)
