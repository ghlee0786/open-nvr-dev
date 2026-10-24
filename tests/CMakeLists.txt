# 저장소 전체에 걸친 시험(모듈 단위 시험은 각 모듈 폴더의 tests/ 에 둔다).
add_executable(nvr_smoke_test smoke_test.cpp)
target_link_libraries(nvr_smoke_test PRIVATE GTest::gtest_main)
gtest_discover_tests(nvr_smoke_test)

# CMakeLists.txt 가 있는 하위 폴더는 모두 넣는다 — 새 시험 폴더를 더할 때 이 파일을 고치지 않는다.
file(GLOB _nvr_test_dirs LIST_DIRECTORIES true ${CMAKE_CURRENT_SOURCE_DIR}/*)
list(SORT _nvr_test_dirs)
foreach(dir IN LISTS _nvr_test_dirs)
  if(IS_DIRECTORY ${dir} AND EXISTS ${dir}/CMakeLists.txt)
    add_subdirectory(${dir})
  endif()
endforeach()
