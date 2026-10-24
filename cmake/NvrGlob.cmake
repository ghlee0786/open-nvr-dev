# 모듈 소스 · 시험 목록을 glob 으로 모으는 도우미 — 새 파일을 더할 때 CMakeLists.txt 를 고치지 않게 한다.
# cmake/NvrDeps.cmake 가 include 하므로 모든 모듈에서 쓸 수 있다.
include_guard(GLOBAL)

# nvr_glob_sources(<out> <dir>) — <dir>/*.cpp. 플랫폼 · 옵션 예외:
#   *_win.cpp · kwk_dpapi.cpp 는 WIN32 만, *_linux.cpp · kwk_systemd.cpp 는 비 WIN32 만,
#   kwk_test.cpp(시험용 KWK 공급자)는 NVR_INSECURE_DEV 만.
function(nvr_glob_sources out dir)
  file(GLOB _srcs CONFIGURE_DEPENDS ${dir}/*.cpp)
  if(WIN32)
    list(FILTER _srcs EXCLUDE REGEX "(/kwk_systemd|_linux)\\.cpp$")
  else()
    list(FILTER _srcs EXCLUDE REGEX "(/kwk_dpapi|_win)\\.cpp$")
  endif()
  if(NOT NVR_INSECURE_DEV)
    list(FILTER _srcs EXCLUDE REGEX "/kwk_test\\.cpp$")
  endif()
  set(${out} ${_srcs} PARENT_SCOPE)
endfunction()

# nvr_glob_tests(<name> LIBS …) — 현재 폴더의 *_test.cpp 를 GoogleTest 실행 파일 <name> 으로 묶는다.
# *_load_test.cpp 는 NVR_LOAD_TESTS 일 때만 별도 실행 파일(<name> 의 _test → _load_test)로 만들고 라벨 load 를 붙인다.
function(nvr_glob_tests name)
  cmake_parse_arguments(ARG "" "" "LIBS" ${ARGN})
  file(GLOB _tests CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*_test.cpp)
  set(_load ${_tests})
  list(FILTER _load INCLUDE REGEX "_load_test\\.cpp$")
  list(FILTER _tests EXCLUDE REGEX "_load_test\\.cpp$")

  add_executable(${name} ${_tests})
  target_link_libraries(${name} PRIVATE ${ARG_LIBS} GTest::gtest_main)
  gtest_discover_tests(${name} DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)

  if(NVR_LOAD_TESTS AND _load)
    string(REGEX REPLACE "_test$" "" _base ${name})
    add_executable(${_base}_load_test ${_load})
    target_link_libraries(${_base}_load_test PRIVATE ${ARG_LIBS} GTest::gtest_main)
    # 부하 시험은 오래 걸린다(recindex 1,000만 행 등) — ctest 의 기본 --timeout 300 보다 길게 준다.
    gtest_discover_tests(${_base}_load_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 3600 LABELS load)
  endif()
endfunction()
