# 시험 지원 라이브러리(계약 3) — #include "support/test_support.h". 폴더의 *_test.cpp 가 아닌 .cpp 를 묶는다.
find_package(asio CONFIG REQUIRED)

nvr_server_glob(support_srcs "*.cpp")
list(FILTER support_srcs EXCLUDE REGEX "_test\\.cpp$")
add_library(nvr_test_support STATIC ${support_srcs})
target_include_directories(nvr_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(nvr_test_support PUBLIC nvrcore PRIVATE asio::asio)
target_compile_definitions(nvr_test_support PRIVATE NVR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

nvr_server_test(nvr_test_support_test DEPS asio::asio)
# 포트 슬롯 · 할당기 · 시험 카메라 시험은 실제 포트를 bind 한다 — 네트워크 시험 묶음(라벨 net) — scripts/check-parallel.ps1
set_property(DIRECTORY PROPERTY LABELS net)
