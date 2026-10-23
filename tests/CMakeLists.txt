# 저장소 전체에 걸친 시험(모듈 단위 시험은 각 모듈 폴더의 tests/ 에 둔다).
add_executable(nvr_smoke_test smoke_test.cpp)
target_link_libraries(nvr_smoke_test PRIVATE GTest::gtest_main)
gtest_discover_tests(nvr_smoke_test)
