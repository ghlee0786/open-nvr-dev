# release 프리셋 가드(cmake/NvrReleaseGuard.cmake) 시험 — 옵션이 하나라도 어긋나거나 빠지면 FATAL_ERROR 여야 한다.
#   cmake -DNVR_SOURCE_DIR=<저장소> -P release_guard_test.cmake
# FATAL_ERROR 는 스크립트를 끝내므로 경우마다 이 파일을 자식 cmake 로 다시 띄운다(_CASE 가 정의된 실행).
include(${NVR_SOURCE_DIR}/cmake/NvrReleaseGuard.cmake)
if(DEFINED _CASE)
  nvr_release_guard()
  return()
endif()

set(_names NVR_INSECURE_DEV NVR_TEST_HOOKS NVR_ENABLE_SCALEOUT NVR_BUILD_TESTS KC_STRICT_INTEGRITY)
set(_good OFF OFF OFF OFF ON)
set(_flipped ON ON ON ON OFF)

# _run(<기대: PASS|FAIL> <기대 메시지에 들어갈 이름|""> <설명> -D…)
function(_run expect name what)
  execute_process(
    COMMAND ${CMAKE_COMMAND} -D_CASE=1 -DNVR_SOURCE_DIR=${NVR_SOURCE_DIR} ${ARGN} -P ${CMAKE_CURRENT_LIST_FILE}
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  # 자식의 오류 출력은 콘솔 코드 페이지로 바뀌어 올 수 있으니 ASCII 부분(절 번호 · 옵션 이름)만 본다.
  set(ok FALSE)
  if(expect STREQUAL "PASS" AND rc EQUAL 0)
    set(ok TRUE)
  elseif(expect STREQUAL "FAIL" AND NOT rc EQUAL 0 AND err MATCHES "PRD R21[.]5" AND err MATCHES "${name}=")
    set(ok TRUE)
  endif()
  if(ok)
    message(STATUS "통과: ${what}")
  else()
    message(SEND_ERROR "실패: ${what} — 기대 ${expect}, 종료 코드 ${rc}\n${err}")
  endif()
endfunction()

function(_defs out skip flip)
  set(defs "")
  foreach(i RANGE 4)
    list(GET _names ${i} n)
    if(n STREQUAL skip)
      continue()
    endif()
    if(n STREQUAL flip)
      list(GET _flipped ${i} v)
    else()
      list(GET _good ${i} v)
    endif()
    list(APPEND defs "-D${n}=${v}")
  endforeach()
  set(${out} ${defs} PARENT_SCOPE)
endfunction()

_defs(d "" "")
_run(PASS "" "강제 값이 모두 맞으면 통과" ${d})
# 참 · 거짓을 다른 철자로 써도 같은 값으로 본다.
_run(PASS "" "철자가 달라도(TRUE · 0 · No) 값이 맞으면 통과"
  -DNVR_INSECURE_DEV=0 -DNVR_TEST_HOOKS=No -DNVR_ENABLE_SCALEOUT=FALSE -DNVR_BUILD_TESTS=off -DKC_STRICT_INTEGRITY=TRUE)
foreach(n IN LISTS _names)
  _defs(d "" ${n})
  _run(FAIL ${n} "${n} 하나만 어긋나면 실패" ${d})
  _defs(d ${n} "")
  _run(FAIL ${n} "${n} 이 정의되지 않으면 실패" ${d})
endforeach()
