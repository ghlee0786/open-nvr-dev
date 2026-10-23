add_executable(nvrcore_test
  encoding_test.cpp
  legacy_hash_test.cpp
  uuid_time_test.cpp
  nal_test.cpp
  media_protocol_test.cpp
  dto_test.cpp
  log_test.cpp
)
target_link_libraries(nvrcore_test PRIVATE nvrcore GTest::gtest_main)
gtest_discover_tests(nvrcore_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)
