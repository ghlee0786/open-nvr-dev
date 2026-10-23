# 시험 지원 라이브러리(계약 3) — #include "support/test_support.h"
find_package(asio CONFIG REQUIRED)

add_library(nvr_test_support STATIC test_support.cpp process.cpp)
target_include_directories(nvr_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(nvr_test_support PUBLIC nvrcore PRIVATE asio::asio)
target_compile_definitions(nvr_test_support PRIVATE NVR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

nvr_server_test(nvr_test_support_test SOURCES test_support_test.cpp DEPS asio::asio)
