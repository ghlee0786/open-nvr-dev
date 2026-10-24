# 빌드 정보(PRD R21.1 · R21.3) — project() 뒤에 한 번 include 한다(libs/nvrcore/CMakeLists.txt).
# - <빌드>/generated/nvr_buildinfo.h 를 만들고 INTERFACE 대상 nvr_buildinfo 로 내보낸다.
# - 루트 디렉터리 처리가 끝날 때(cmake_language DEFER) 모든 exe/dll 에 같은 버전의 VERSIONINFO 를 붙인다 —
#   각 CMakeLists.txt 를 고치지 않고 새 대상도 저절로 받는다.
# 값은 구성할 때 정해진다: 커밋 · 빌드 시각은 cmake 를 다시 돌려야 바뀐다(빌드마다 헤더를 바꾸면 매번 다시 컴파일된다).
include_guard(GLOBAL)

set(NVR_PRODUCT_NAME "NVR")
set(NVR_PRODUCT_VERSION "${CMAKE_PROJECT_VERSION}")
set(NVR_PROTO_VERSION 1)
set(NVR_BUILD_NUMBER 0 CACHE STRING "빌드 번호(CI 가 매기고 되돌리지 않는다, 표시는 bNNNN)")
# VERSIONINFO 의 네 번째 칸은 16비트다.
if(NOT NVR_BUILD_NUMBER MATCHES "^[0-9]+$" OR NVR_BUILD_NUMBER GREATER 65535)
  message(FATAL_ERROR "NVR_BUILD_NUMBER 는 0~65535 의 정수여야 한다(현재 \"${NVR_BUILD_NUMBER}\")")
endif()

set(NVR_GIT_COMMIT "unknown")
find_package(Git QUIET)
if(GIT_FOUND)
  execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse HEAD
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE _nvr_commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE _nvr_git_rc)
  if(_nvr_git_rc EQUAL 0 AND _nvr_commit)
    set(NVR_GIT_COMMIT "${_nvr_commit}")
  endif()
endif()
# SOURCE_DATE_EPOCH 가 있으면 그 시각을 쓴다(재현 빌드).
string(TIMESTAMP NVR_BUILD_TIME_UTC "%Y-%m-%dT%H:%M:%SZ" UTC)

set(NVR_BUILDINFO_DIR ${CMAKE_BINARY_DIR}/generated)
configure_file(${CMAKE_CURRENT_LIST_DIR}/nvr_buildinfo.h.in ${NVR_BUILDINFO_DIR}/nvr_buildinfo.h @ONLY)
add_library(nvr_buildinfo INTERFACE)
target_include_directories(nvr_buildinfo INTERFACE ${NVR_BUILDINFO_DIR})

# 판 검사(cmake/NvrEdition.cmake) 시험. 판 옵션은 project() 앞에서 검사되므로 시험도 cmake 폴더에 두고,
# project() 뒤 처음 도는 이 파일에서 등록한다.
if(NVR_BUILD_TESTS)
  add_test(NAME build.edition_guard
    COMMAND ${CMAKE_COMMAND} -DNVR_SOURCE_DIR=${PROJECT_SOURCE_DIR} -DWORK_DIR=${CMAKE_BINARY_DIR}/edition_guard
            -P ${CMAKE_CURRENT_LIST_DIR}/tests/edition_guard_test.cmake)
  set_tests_properties(build.edition_guard PROPERTIES TIMEOUT 120)
endif()

function(_nvr_collect_targets dir out)
  get_property(_targets DIRECTORY ${dir} PROPERTY BUILDSYSTEM_TARGETS)
  get_property(_subdirs DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
  foreach(_sub IN LISTS _subdirs)
    _nvr_collect_targets(${_sub} _sub_targets)
    list(APPEND _targets ${_sub_targets})
  endforeach()
  set(${out} ${_targets} PARENT_SCOPE)
endfunction()

# 루트 처리 끝에 불린다. 이미 .rc 를 가진 대상은 건너뛴다 — VERSIONINFO 가 둘이면 링크가 실패한다.
# 리소스에는 버전만 넣는다(커밋 · 시각을 넣으면 커밋마다 모든 exe/dll 이 다시 링크된다).
function(_nvr_attach_version_resources NVR_PRODUCT_NAME NVR_PRODUCT_VERSION NVR_BUILDINFO_DIR)
  if(NOT WIN32)
    return()
  endif()
  _nvr_collect_targets(${CMAKE_SOURCE_DIR} _targets)
  string(REPLACE "." ";" _v "${NVR_PRODUCT_VERSION}.0.0")
  list(GET _v 0 NVR_RC_MAJOR)
  list(GET _v 1 NVR_RC_MINOR)
  list(GET _v 2 NVR_RC_PATCH)
  foreach(_target IN LISTS _targets)
    get_target_property(_type ${_target} TYPE)
    if(_type STREQUAL "EXECUTABLE")
      set(NVR_RC_FILETYPE VFT_APP)
      set(_suffix ${CMAKE_EXECUTABLE_SUFFIX})
    elseif(_type STREQUAL "SHARED_LIBRARY" OR _type STREQUAL "MODULE_LIBRARY")
      set(NVR_RC_FILETYPE VFT_DLL)
      set(_suffix ${CMAKE_SHARED_LIBRARY_SUFFIX})
    else()
      continue()
    endif()
    get_target_property(_srcs ${_target} SOURCES)
    if(_srcs MATCHES "\\.rc(;|$)")
      continue()
    endif()
    get_target_property(_name ${_target} OUTPUT_NAME)
    if(NOT _name)
      set(_name ${_target})
    endif()
    set(NVR_RC_TARGET ${_target})
    set(NVR_RC_FILENAME ${_name}${_suffix})
    set(_rc ${NVR_BUILDINFO_DIR}/version/${_target}.rc)
    configure_file(${CMAKE_CURRENT_FUNCTION_LIST_DIR}/nvr_version.rc.in ${_rc} @ONLY)
    target_sources(${_target} PRIVATE ${_rc})
  endforeach()
endfunction()
# 지연 호출의 인자는 실행할 때 풀리고 그때는 루트 범위라 이 파일의 변수가 없다 — EVAL 로 지금 값을 박아 넣는다.
cmake_language(EVAL CODE "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL _nvr_attach_version_resources
  [[${NVR_PRODUCT_NAME}]] [[${NVR_PRODUCT_VERSION}]] [[${NVR_BUILDINFO_DIR}]])")
