# release 프리셋 강제 값(PRD R21.5). 호출한 쪽 변수를 보고, 하나라도 다르면 FATAL_ERROR.
# 스크립트 모드(cmake -P)에서도 부를 수 있다 — tests/build/release_guard_test.cmake 가 그렇게 쓴다.
include_guard(GLOBAL)

function(nvr_release_guard)
  set(_required
    NVR_INSECURE_DEV OFF
    NVR_TEST_HOOKS OFF
    NVR_ENABLE_SCALEOUT OFF
    NVR_BUILD_TESTS OFF
    KC_STRICT_INTEGRITY ON)
  set(_bad "")
  while(_required)
    list(POP_FRONT _required _name _want)
    # 정의되지 않은 값은 각 CMakeLists 의 기본값을 따르게 되므로 강제한 것이 아니다 — 어긋남으로 본다.
    if(NOT DEFINED ${_name})
      list(APPEND _bad "${_name}=${_want}(현재 정의 안 됨)")
    elseif((_want AND NOT ${_name}) OR (NOT _want AND ${_name}))
      list(APPEND _bad "${_name}=${_want}(현재 \"${${_name}}\")")
    endif()
  endwhile()
  if(_bad)
    list(JOIN _bad "\n  " _msg)
    message(FATAL_ERROR "release 프리셋은 아래 값을 강제한다(PRD R21.5):\n  ${_msg}")
  endif()
endfunction()
