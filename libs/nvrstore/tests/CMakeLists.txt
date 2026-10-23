# TempDir 은 apps/nvr-server/tests/support 의 nvr_test_support(계약 3)를 쓴다 — 대상 이름은 생성 단계에서 풀린다.
add_executable(nvrstore_test
  block_test.cpp
  recovery_test.cpp
  recindex_test.cpp
  keys_test.cpp
)
target_link_libraries(nvrstore_test PRIVATE nvrstore nvr_test_support GTest::gtest_main)
gtest_discover_tests(nvrstore_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)
