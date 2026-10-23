find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

# 알고리즘 KAT · C API · AeadContext
add_executable(kcrypto_test
  test_aria.cpp
  test_lea.cpp
  test_gcm.cpp
  test_hash.cpp
  test_drbg.cpp
  test_api.cpp)
target_link_libraries(kcrypto_test PRIVATE kcrypto GTest::gtest_main)
gtest_discover_tests(kcrypto_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)

# 상태기계 — 실패 주입이 다른 시험의 프로세스 상태와 섞이지 않게 실행 파일을 따로 둔다.
add_executable(kcrypto_state_test test_state.cpp)
target_link_libraries(kcrypto_state_test PRIVATE kcrypto GTest::gtest_main)
gtest_discover_tests(kcrypto_state_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)
