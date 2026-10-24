# 판 검사(cmake/NvrEdition.cmake) 시험 — release 프리셋에서 dev 판, installed 판에서 평문 · 시험 훅이면 FATAL_ERROR 여야 한다.
#   cmake -DNVR_SOURCE_DIR=<저장소> -DWORK_DIR=<빈 작업 폴더> -P edition_guard_test.cmake
# FATAL_ERROR 는 스크립트를 끝내므로 경우마다 이 파일을 자식 cmake 로 다시 띄운다(_CASE 가 정의된 실행).
include(${NVR_SOURCE_DIR}/cmake/NvrEdition.cmake)
if(DEFINED _CASE)
  nvr_edition_guard()
  return()
endif()

# _check(<기대: PASS|FAIL> <기대 메시지의 ASCII 조각> <설명> <rc> <err>)
# 자식의 오류 출력은 콘솔 코드 페이지로 바뀌어 올 수 있으니 ASCII 부분(옵션 이름)만 본다.
function(_check expect needle what rc err)
  set(ok FALSE)
  if(expect STREQUAL "PASS" AND rc EQUAL 0)
    set(ok TRUE)
  elseif(expect STREQUAL "FAIL" AND NOT rc EQUAL 0 AND err MATCHES "${needle}")
    set(ok TRUE)
  endif()
  if(ok)
    message(STATUS "통과: ${what}")
  else()
    message(SEND_ERROR "실패: ${what} — 기대 ${expect}, 종료 코드 ${rc}\n${err}")
  endif()
endfunction()

# _run(<기대> <조각> <설명> -D…) — 가드 함수만 스크립트 모드로 부른다.
function(_run expect needle what)
  execute_process(
    COMMAND ${CMAKE_COMMAND} -D_CASE=1 -DNVR_SOURCE_DIR=${NVR_SOURCE_DIR} ${ARGN} -P ${CMAKE_CURRENT_LIST_FILE}
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
  _check(${expect} "${needle}" "${what}" "${rc}" "${err}")
endfunction()

_run(PASS "" "dev 판은 평문 · 시험 훅을 켤 수 있다" -DNVR_EDITION=dev -DNVR_INSECURE_DEV=ON -DNVR_TEST_HOOKS=ON)
_run(PASS "" "installed 판 · 평문 · 시험 훅 끔이면 통과" -DNVR_EDITION=installed -DNVR_INSECURE_DEV=OFF -DNVR_TEST_HOOKS=OFF)
_run(PASS "" "release 프리셋 + installed 면 통과"
  -DNVR_PRESET=release -DNVR_EDITION=installed -DNVR_INSECURE_DEV=OFF -DNVR_TEST_HOOKS=OFF)
_run(FAIL "NVR_EDITION=installed" "release 프리셋 + NVR_EDITION=dev 면 실패"
  -DNVR_PRESET=release -DNVR_EDITION=dev -DNVR_INSECURE_DEV=OFF -DNVR_TEST_HOOKS=OFF)
_run(FAIL "NVR_INSECURE_DEV=ON" "installed 판 + NVR_INSECURE_DEV=ON 이면 실패" -DNVR_EDITION=installed -DNVR_INSECURE_DEV=ON)
_run(FAIL "NVR_TEST_HOOKS=ON" "installed 판 + NVR_TEST_HOOKS=ON 이면 실패" -DNVR_EDITION=installed -DNVR_TEST_HOOKS=ON)
_run(FAIL "NVR_EDITION" "NVR_EDITION 이 installed · dev 가 아니면 실패" -DNVR_EDITION=beta)

# 실제 구성: release 프리셋에 -D 로 덮어쓰면 project() 앞에서 멈춘다(컴파일러 탐색 · vcpkg 설치 전).
# 프리셋의 생성기가 Visual Studio 라 Windows 에서만 돈다.
if(CMAKE_HOST_WIN32 AND DEFINED WORK_DIR)
  foreach(_c "NVR_EDITION=dev|NVR_EDITION=installed" "NVR_INSECURE_DEV=ON|NVR_INSECURE_DEV")
    string(REPLACE "|" ";" _parts "${_c}")
    list(GET _parts 0 _def)
    list(GET _parts 1 _needle)
    string(MAKE_C_IDENTIFIER "${_def}" _dir)
    file(REMOVE_RECURSE ${WORK_DIR}/${_dir})
    execute_process(
      COMMAND ${CMAKE_COMMAND} -S ${NVR_SOURCE_DIR} -B ${WORK_DIR}/${_dir} --preset release -D${_def}
      RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    _check(FAIL "${_needle}" "release 프리셋 구성 + -D${_def} 면 구성 실패" "${rc}" "${err}")
    file(REMOVE_RECURSE ${WORK_DIR}/${_dir})
  endforeach()
endif()
