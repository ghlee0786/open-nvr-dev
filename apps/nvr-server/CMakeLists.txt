# nvr-server — 영역(src/<area>)마다 정적 라이브러리 nvrsrv_<area> 를 두고, src/app 이 실행 파일 nvr-server 로 묶는다.
# 각 영역은 자기 폴더의 CMakeLists.txt 만 가진다 — 새 영역을 더할 때 이 파일을 고치지 않는다(계약 3).
set(NVR_SERVER_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)

# nvr_server_module(<area> SOURCES … DEPS …) → nvrsrv_<area>. include 는 src 기준(#include "db/database.h").
# SOURCES 가 없으면 헤더 전용 INTERFACE 대상으로 만든다.
function(nvr_server_module area)
  cmake_parse_arguments(ARG "" "" "SOURCES;DEPS" ${ARGN})
  set(target nvrsrv_${area})
  if(ARG_SOURCES)
    add_library(${target} STATIC ${ARG_SOURCES})
    target_include_directories(${target} PUBLIC ${NVR_SERVER_SRC_DIR})
    target_link_libraries(${target} PUBLIC ${ARG_DEPS})
  else()
    add_library(${target} INTERFACE)
    target_include_directories(${target} INTERFACE ${NVR_SERVER_SRC_DIR})
    target_link_libraries(${target} INTERFACE ${ARG_DEPS})
  endif()
endfunction()

# nvr_server_test(<name> SOURCES … DEPS …) → GoogleTest 실행 파일. NVR_SOURCE_DIR 로 저장소 루트를 알려 준다.
function(nvr_server_test name)
  cmake_parse_arguments(ARG "" "" "SOURCES;DEPS" ${ARGN})
  add_executable(${name} ${ARG_SOURCES})
  target_link_libraries(${name} PRIVATE GTest::gtest_main nvr_test_support ${ARG_DEPS})
  target_compile_definitions(${name} PRIVATE NVR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  gtest_discover_tests(${name} DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)
endfunction()

# 폴더 이름순. 대상 이름으로 링크하므로 서로의 순서에 기대지 않는다.
function(nvr_server_add_subdirs base)
  file(GLOB dirs LIST_DIRECTORIES true ${base}/*)
  list(SORT dirs)
  foreach(dir IN LISTS dirs)
    if(EXISTS ${dir}/CMakeLists.txt)
      add_subdirectory(${dir})
    endif()
  endforeach()
endfunction()

nvr_server_add_subdirs(${NVR_SERVER_SRC_DIR})
if(NVR_BUILD_TESTS)
  nvr_server_add_subdirs(${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()
