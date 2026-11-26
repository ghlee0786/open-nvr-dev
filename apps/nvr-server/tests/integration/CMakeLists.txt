# 종단 통합 시험(완료 기준 4 · 5 · 7) — build/bin 의 nvr-server 를 자식 프로세스로 띄우고 REST · Media 로만 본다.
# 주제마다 <주제>_test.cpp 를 더한다(자동으로 모인다). 공용 도우미는 server_env.{h,cpp}.
find_package(asio CONFIG REQUIRED)
find_package(httplib CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_test(nvr_server_integration_test
  SOURCES server_env.cpp
  DEPS nvrcore httplib::httplib asio::asio unofficial::sqlite3::sqlite3 nvrtls_testing
  # SERIAL: 서버 여러 개를 차례로 띄우고(키 생성 → 기동) 다시 띄우는 시험. Linux 의 systemd-creds KWK 는 기계에 하나라
  # 다른 시험이 그 사이에 새 데이터 폴더의 키를 만들면 이 서버들의 KEK 를 다시 열 수 없다 — 혼자 돈다.
  SERIAL "Failover.*:Routes.*")
# NVR_CERT_DIR — 인증 구성 기대 목록(routes-<구성>.txt, PRD R21.5). NVR_EXPORT_EXE — 왕복 시험의 내보내기(S5 R3)
target_compile_definitions(nvr_server_integration_test PRIVATE NVR_SERVER_EXE="$<TARGET_FILE:nvr-server>"
  NVR_EXPORT_EXE="$<TARGET_FILE:nvr-export>"
  NVR_CERT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../certification")
if(WIN32)
  target_link_libraries(nvr_server_integration_test PRIVATE iphlpapi)  # listeningPorts(GetExtendedTcpTable)
endif()
add_dependencies(nvr_server_integration_test nvr-server nvr-export)
# 네트워크 시험 묶음(라벨 net) — scripts/check-parallel.ps1 이 슬롯 여러 개로 동시에 돌려 포트 격리를 증명한다.
set_property(DIRECTORY PROPERTY LABELS net)
