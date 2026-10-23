find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

# 알고리즘 KAT · C API · AeadContext · CSP 제로화 · 무결성. 알고리즘 C++ 클래스는 모듈이 내보내지 않으므로
# 같은 목적 파일(kcrypto_algo)을 직접 링크하고, C API 는 공유 라이브러리 kcrypto 로 부른다.
add_executable(kcrypto_test
  test_aria.cpp
  test_lea.cpp
  test_gcm.cpp
  test_hash.cpp
  test_drbg.cpp
  test_api.cpp
  test_zeroize.cpp
  test_integrity.cpp)
target_link_libraries(kcrypto_test PRIVATE kcrypto kcrypto_algo GTest::gtest_main ${CMAKE_DL_LIBS})
if(KC_STRICT_INTEGRITY)
  target_compile_definitions(kcrypto_test PRIVATE KC_STRICT_INTEGRITY)
endif()
gtest_discover_tests(kcrypto_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)

# 시험 벡터 도구(kcrypto_cavp)가 공개 벡터 견본에 대해 기대 응답을 그대로 쓰는지.
add_test(NAME kcrypto_cavp_sample
  COMMAND ${CMAKE_COMMAND}
    -DTOOL=$<TARGET_FILE:kcrypto_cavp>
    -DREQ=${CMAKE_CURRENT_SOURCE_DIR}/cavp/sample.req
    -DEXPECT=${CMAKE_CURRENT_SOURCE_DIR}/cavp/sample.rsp
    -DOUT=${CMAKE_CURRENT_BINARY_DIR}/cavp_sample.rsp
    -P ${CMAKE_CURRENT_SOURCE_DIR}/cavp/run_cavp.cmake)
set_tests_properties(kcrypto_cavp_sample PROPERTIES TIMEOUT 60)

# 상태기계 — 실패 주입이 다른 시험의 프로세스 상태와 섞이지 않게 실행 파일을 따로 둔다.
add_executable(kcrypto_state_test test_state.cpp)
target_link_libraries(kcrypto_state_test PRIVATE kcrypto GTest::gtest_main)
gtest_discover_tests(kcrypto_state_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)
