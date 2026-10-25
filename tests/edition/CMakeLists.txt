# 판 분리 시험(작업 목록 O22 · PRD R22.14): 판 검사(release 프리셋 + dev · 평문 · 시험 훅이면 구성 실패) ·
# 판 정보 밖 코드의 이름 · 포트 숫자 정적 검사 · nvr-server 실행 인자의 교차 거부.
# 판 정보의 기본값 표 · 거부 규칙 단위 시험은 libs/nvrcore/tests/edition_test.cpp 에 있다.
add_test(NAME build.edition_guard
  COMMAND ${CMAKE_COMMAND} -DNVR_SOURCE_DIR=${PROJECT_SOURCE_DIR} -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/guard
          -P ${CMAKE_CURRENT_SOURCE_DIR}/edition_guard_test.cmake)
set_tests_properties(build.edition_guard PROPERTIES TIMEOUT 120)

add_executable(nvr_edition_static_test edition_static_test.cpp)
target_link_libraries(nvr_edition_static_test PRIVATE GTest::gtest_main)
target_compile_definitions(nvr_edition_static_test PRIVATE NVR_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
gtest_discover_tests(nvr_edition_static_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 120)

# nvr-server · 시험 지원(apps/nvr-server/tests/support)은 apps/ 에서 이미 만들어졌다(루트가 tests/ 를 마지막에 넣는다).
if(TARGET nvr-server AND TARGET nvr_test_support)
  find_package(asio CONFIG REQUIRED)
  add_executable(nvr_edition_server_test edition_server_test.cpp)
  target_link_libraries(nvr_edition_server_test PRIVATE nvr_test_support nvrcore asio::asio GTest::gtest_main)
  target_compile_definitions(nvr_edition_server_test PRIVATE NVR_SERVER_EXE="$<TARGET_FILE:nvr-server>")
  add_dependencies(nvr_edition_server_test nvr-server)
  gtest_discover_tests(nvr_edition_server_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)
endif()
