# nvr-server — 영역(src/<area>)마다 정적 라이브러리 nvrsrv_<area> 를 두고, src/app 이 실행 파일 nvr-server 로 묶는다.
# 각 영역은 자기 폴더의 CMakeLists.txt 만 가진다 — 새 영역을 더할 때 이 파일을 고치지 않는다(계약 3).
# 소스 · 시험은 폴더를 glob 으로 모은다 — 기존 영역에 파일을 더할 때 CMakeLists.txt 를 고치지 않는다.
set(NVR_SERVER_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)

# nvr_server_glob(<out> <pattern>) — 현재 폴더에서 <pattern> 에 맞는 파일(이름순).
# *_win.cpp · *_win_test.cpp 는 WIN32 일 때만, *_linux.cpp · *_linux_test.cpp 는 UNIX 일 때만 넣는다.
function(nvr_server_glob out pattern)
  file(GLOB _files CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${pattern})
  if(NOT WIN32)
    list(FILTER _files EXCLUDE REGEX "_win(_test)?\\.cpp$")
  endif()
  if(NOT UNIX)
    list(FILTER _files EXCLUDE REGEX "_linux(_test)?\\.cpp$")
  endif()
  list(SORT _files)
  set(${out} ${_files} PARENT_SCOPE)
endfunction()

# nvr_server_module(<area> [SOURCES <생성 소스…>] DEPS …) → nvrsrv_<area>. 소스는 폴더의 *.cpp 와 SOURCES 다.
# include 는 src 기준(#include "db/database.h"). 소스가 없으면 헤더 전용 INTERFACE 대상으로 만든다.
# 대상 이름을 전역 속성 NVR_SERVER_MODULES 에 더한다 — nvr-server 와 nvrsrv_api 가 그 목록 전부를 링크한다.
function(nvr_server_module area)
  cmake_parse_arguments(ARG "" "" "SOURCES;DEPS" ${ARGN})
  set(target nvrsrv_${area})
  nvr_server_glob(srcs "*.cpp")
  list(APPEND srcs ${ARG_SOURCES})
  if(srcs)
    add_library(${target} STATIC ${srcs})
    target_include_directories(${target} PUBLIC ${NVR_SERVER_SRC_DIR})
    target_link_libraries(${target} PUBLIC ${ARG_DEPS})
  else()
    add_library(${target} INTERFACE)
    target_include_directories(${target} INTERFACE ${NVR_SERVER_SRC_DIR})
    target_link_libraries(${target} INTERFACE ${ARG_DEPS})
  endif()
  set_property(GLOBAL APPEND PROPERTY NVR_SERVER_MODULES ${target})
endfunction()

# nvr_server_test_executable(<name> <소스…> DEPS … [PROPERTIES …] [SERIAL <gtest 필터>]) — GoogleTest 실행 파일 하나.
# NVR_SOURCE_DIR 로 저장소 루트를 알려 준다. SERIAL 에 든 시험(gtest 필터, 'A.B:C.*')만 RUN_SERIAL 로 따로 등록한다 —
# ctest -j 에서 다른 시험과 겹치면 재는 값(시간 상한)이 흔들리는 시험. 나머지는 그 필터를 뺀 채 함께 돈다.
# NET <gtest 필터>: 그 시험만 라벨 net(네트워크 시험 묶음 — scripts/check-parallel.ps1)을 붙인다. 폴더 전체가 네트워크
# 시험이 아닐 때 쓴다(폴더 전체면 set_property(DIRECTORY PROPERTY LABELS net)). SERIAL 과 함께 쓰지 않는다.
function(nvr_server_test_executable name)
  cmake_parse_arguments(ARG "" "SERIAL;NET" "DEPS;PROPERTIES" ${ARGN})
  add_executable(${name} ${ARG_UNPARSED_ARGUMENTS})
  target_link_libraries(${name} PRIVATE GTest::gtest_main nvr_test_support ${ARG_DEPS})
  target_compile_definitions(${name} PRIVATE NVR_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  if(ARG_SERIAL AND ARG_NET)
    message(FATAL_ERROR "${name}: SERIAL 과 NET 을 함께 줄 수 없다")
  elseif(ARG_SERIAL)
    set(split "${ARG_SERIAL}")
    set(split_props RUN_SERIAL TRUE)
  elseif(ARG_NET)
    set(split "${ARG_NET}")
    set(split_props LABELS net)
  endif()
  if(split)
    gtest_discover_tests(${name} DISCOVERY_MODE PRE_TEST TEST_FILTER "-${split}"
      PROPERTIES TIMEOUT 300 ${ARG_PROPERTIES})
    gtest_discover_tests(${name} DISCOVERY_MODE PRE_TEST TEST_FILTER "${split}"
      PROPERTIES TIMEOUT 300 ${split_props} ${ARG_PROPERTIES})
  else()
    gtest_discover_tests(${name} DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300 ${ARG_PROPERTIES})
  endif()
endfunction()

# nvr_server_test(<name> [SOURCES <도우미 소스…>] DEPS …) → 폴더의 *_test.cpp 와 SOURCES 를 실행 파일 <name> 으로 묶는다.
# - *_perf_test.cpp(성능 기준)는 <name 의 _test → _perf_test> 로 따로 묶고 라벨 perf · RUN_SERIAL 을 붙인다
#   (기본 검사에서 빠지고, 다른 시험과 겹쳐 재지 않는다).
# - *_load_test.cpp(대량 부하)는 NVR_LOAD_TESTS 일 때만 <name 의 _test → _load_test> 로 묶고 라벨 load 를 붙인다.
# - SERIAL <gtest 필터>: <name> 안의 그 시험만 RUN_SERIAL. NET <gtest 필터>: 그 시험만 라벨 net(nvr_server_test_executable 참고).
function(nvr_server_test name)
  cmake_parse_arguments(ARG "" "SERIAL;NET" "SOURCES;DEPS" ${ARGN})
  nvr_server_glob(tests "*_test.cpp")
  set(perf ${tests})
  list(FILTER perf INCLUDE REGEX "_perf_test\\.cpp$")
  set(load ${tests})
  list(FILTER load INCLUDE REGEX "_load_test\\.cpp$")
  list(FILTER tests EXCLUDE REGEX "_(perf|load)_test\\.cpp$")
  string(REGEX REPLACE "_test$" "" base ${name})

  nvr_server_test_executable(${name} ${tests} ${ARG_SOURCES} DEPS ${ARG_DEPS} SERIAL "${ARG_SERIAL}" NET "${ARG_NET}")
  if(perf)
    nvr_server_test_executable(${base}_perf_test ${perf} ${ARG_SOURCES} DEPS ${ARG_DEPS}
      PROPERTIES LABELS perf RUN_SERIAL TRUE)
  endif()
  if(NVR_LOAD_TESTS AND load)
    # 부하 시험은 오래 걸린다 — ctest 의 기본 --timeout 300 보다 길게 준다.
    nvr_server_test_executable(${base}_load_test ${load} ${ARG_SOURCES} DEPS ${ARG_DEPS}
      PROPERTIES TIMEOUT 3600 LABELS load)
  endif()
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

# 모든 영역이 등록된 뒤에 링크한다 — app 은 폴더 이름순으로 대부분의 영역보다 먼저 구성된다.
# nvrsrv_api 도 영역 전부를 링크해 라우트 파일(api/routes_*.cpp)이 RouteContext 의 어느 서비스든 부를 수 있게 한다.
# 영역들이 nvrsrv_api 를 링크하므로 정적 라이브러리 순환이 생긴다 — CMake 가 링크 줄에서 순환 묶음을 되풀이해 풀고,
# 단일 패스 링커(GNU ld)에서 깊은 사슬이 남지 않도록 되풀이 횟수를 넉넉히 둔다.
get_property(NVR_SERVER_MODULES GLOBAL PROPERTY NVR_SERVER_MODULES)
target_link_libraries(nvr-server PRIVATE ${NVR_SERVER_MODULES})
set(_nvr_api_deps ${NVR_SERVER_MODULES})
list(REMOVE_ITEM _nvr_api_deps nvrsrv_api)
target_link_libraries(nvrsrv_api PUBLIC ${_nvr_api_deps})
set_property(TARGET nvrsrv_api PROPERTY LINK_INTERFACE_MULTIPLICITY 4)

if(NVR_BUILD_TESTS)
  nvr_server_add_subdirs(${CMAKE_CURRENT_SOURCE_DIR}/tests)
  # 통합 시험 가운데 1판 데이터 폴더(키 · nvr.db · 감사 행)를 시험 프로세스에서 미리 만드는 것(node_keys_test.cpp)이
  # 서버 조립 라이브러리를 쓴다.
  target_link_libraries(nvr_server_integration_test PRIVATE nvrsrv_app)
endif()
