# 실행 파일 옆 런타임 DLL(Windows) — 시험 · 앱 exe 를 ctest · PATH 없이 직접 돌려도 Qt · FFmpeg · vcpkg DLL 을 찾게 한다.
# DLL 이 없으면 Windows 가 '시스템 오류: …dll 이(가) 없어…' 모달 창을 띄우고 닫을 때까지 프로세스가 멈춘다(무인 작업자에서 실제로 떴다).
# - cmake/NvrDeps.cmake 가 include 하고, 루트 처리가 끝날 때(cmake_language DEFER) 모든 실행 파일을 출력 폴더별로 묶는다 —
#   각 CMakeLists.txt 를 고치지 않고 새 exe · 시험도 저절로 받는다.
# - 출력 폴더마다 대상 nvr_runtime_dlls_<n> 하나가 그 폴더의 exe 들이 쓰는 DLL 을 한 번에 복사한다(cmake/NvrRuntimeDllsCopy.cmake,
#   시각이 같은 파일은 건너뛴다). 그 폴더의 exe 마다 add_dependencies 로 걸어 --target 하나만 빌드해도 들어온다.
# Linux 는 빌드 트리 RUNPATH 로 이미 찾으므로 하지 않는다.
include_guard(GLOBAL)

# 루트 처리 끝에 불린다. 대상 목록은 cmake/NvrBuildInfo.cmake 의 _nvr_collect_targets 로 모은다.
function(_nvr_setup_runtime_dlls copy_script)
  if(NOT WIN32)
    return()
  endif()
  _nvr_collect_targets(${CMAKE_SOURCE_DIR} _targets)
  set(_dirs)
  foreach(_target IN LISTS _targets)
    get_target_property(_type ${_target} TYPE)
    get_target_property(_imported ${_target} IMPORTED)
    if(NOT _type STREQUAL "EXECUTABLE" OR _imported)
      continue()
    endif()
    get_target_property(_out ${_target} RUNTIME_OUTPUT_DIRECTORY)
    if(NOT _out)
      get_target_property(_out ${_target} BINARY_DIR)
    endif()
    list(FIND _dirs "${_out}" _n)
    if(_n EQUAL -1)
      list(LENGTH _dirs _n)
      list(APPEND _dirs "${_out}")
      set(_first_${_n} ${_target})
    endif()
    list(APPEND _members_${_n} ${_target})
  endforeach()

  list(LENGTH _dirs _count)
  if(_count EQUAL 0)
    return()
  endif()
  math(EXPR _last "${_count} - 1")
  foreach(_n RANGE ${_last})
    # exe 수십 개 × DLL 수십 개는 명령줄 길이(cmd 8191자)를 넘으므로 목록은 파일로 넘긴다.
    set(_content)
    foreach(_target IN LISTS _members_${_n})
      string(APPEND _content "$<JOIN:$<TARGET_RUNTIME_DLLS:${_target}>,\n>\n")
    endforeach()
    set(_list ${CMAKE_BINARY_DIR}/runtime_dlls/${_n}-$<CONFIG>.txt)
    file(GENERATE OUTPUT ${_list} CONTENT "${_content}")
    add_custom_target(nvr_runtime_dlls_${_n}
      COMMAND ${CMAKE_COMMAND} -DNVR_DLL_LIST=${_list} -DNVR_DEST=$<TARGET_FILE_DIR:${_first_${_n}}>
              -DNVR_CONFIG=$<CONFIG> -P ${copy_script}
      COMMENT "런타임 DLL 복사(${_first_${_n}} 등 출력 폴더)"
      VERBATIM)
    foreach(_target IN LISTS _members_${_n})
      add_dependencies(${_target} nvr_runtime_dlls_${_n})
    endforeach()
  endforeach()
endfunction()

# 지연 호출의 인자는 실행할 때 풀린다 — EVAL 로 지금 값을 박아 넣는다(cmake/NvrBuildInfo.cmake 와 같은 방식).
cmake_language(EVAL CODE "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL _nvr_setup_runtime_dlls
  [[${CMAKE_CURRENT_LIST_DIR}/NvrRuntimeDllsCopy.cmake]])")
