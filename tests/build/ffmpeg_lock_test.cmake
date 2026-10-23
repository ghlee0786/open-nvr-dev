# FFmpeg 고정 확인(cmake/NvrFFmpegLock.cmake 의 nvr_verify_ffmpeg_lock) 시험 — 해시가 다르면 구성이 멈춰야 한다.
#   cmake -DNVR_SOURCE_DIR=<저장소> -DWORK_DIR=<빈 작업 폴더> -P ffmpeg_lock_test.cmake
# FATAL_ERROR 는 스크립트를 끝내므로 경우마다 이 파일을 자식 cmake 로 다시 띄운다(_LOCK 이 정의된 실행).
include(${NVR_SOURCE_DIR}/cmake/NvrFFmpegLock.cmake)
if(DEFINED _LOCK)
  nvr_verify_ffmpeg_lock("${_LOCK}" "${_DIR}")
  return()
endif()

# 가짜 FFmpeg 폴더와 그 해시로 만든 lock.
set(dir ${WORK_DIR}/ffmpeg)
file(REMOVE_RECURSE ${WORK_DIR})
file(WRITE ${dir}/bin/avcodec-62.dll "avcodec")
file(WRITE ${dir}/lib/avcodec.lib "avcodec import")
file(SHA256 ${dir}/bin/avcodec-62.dll h1)
file(SHA256 ${dir}/lib/avcodec.lib h2)
string(TOUPPER ${h2} h2_upper)
file(WRITE ${WORK_DIR}/good.lock "# 주석\n\n${h1} bin/avcodec-62.dll\n${h2_upper}\tlib/avcodec.lib\n")
file(WRITE ${WORK_DIR}/missing.lock "${h1} bin/avcodec-62.dll\n${h2} lib/avformat.lib\n")
file(WRITE ${WORK_DIR}/empty.lock "# 해시 줄 없음\n")
file(WRITE ${WORK_DIR}/garbage.lock "${h1} bin/avcodec-62.dll\nnot-a-hash\n")

# _run(<기대: PASS|FAIL> <기대 메시지의 ASCII 조각> <설명> <lock>)
# 자식의 오류 출력은 콘솔 코드 페이지로 바뀌어 올 수 있으니 ASCII 조각(파일 이름 등)만 본다.
function(_run expect needle what lock)
  execute_process(
    COMMAND ${CMAKE_COMMAND} -DNVR_SOURCE_DIR=${NVR_SOURCE_DIR} -D_LOCK=${lock} -D_DIR=${dir}
            -P ${CMAKE_CURRENT_LIST_FILE}
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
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

_run(PASS "" "해시가 모두 맞으면 통과(대소문자 · 탭 · 주석 · 빈 줄 허용)" ${WORK_DIR}/good.lock)
_run(FAIL "avformat[.]lib" "lock 에 적힌 파일이 없으면 실패" ${WORK_DIR}/missing.lock)
_run(FAIL "empty[.]lock" "해시 줄이 없으면 실패" ${WORK_DIR}/empty.lock)
_run(FAIL "not-a-hash" "형식이 틀린 줄이 있으면 실패" ${WORK_DIR}/garbage.lock)
_run(FAIL "nope[.]lock" "lock 파일이 없으면 실패" ${WORK_DIR}/nope.lock)
# 파일 한 바이트를 바꾸면 해시 불일치 — 실제 해시도 메시지에 나온다.
file(APPEND ${dir}/lib/avcodec.lib "!")
file(SHA256 ${dir}/lib/avcodec.lib h2_new)
_run(FAIL "${h2_new}" "파일이 바뀌면 해시 불일치로 실패" ${WORK_DIR}/good.lock)

# 저장소의 deps/ffmpeg.lock 이 읽히는 형식인지(해시 줄 수) — 실제 해시 대조는 구성 때 nvr_import_ffmpeg() 가 한다.
file(STRINGS ${NVR_SOURCE_DIR}/deps/ffmpeg.lock lines REGEX "^[0-9a-f]+[ \t]+[^ \t]+$")
list(LENGTH lines n)
if(n LESS 1)
  message(SEND_ERROR "실패: deps/ffmpeg.lock 에 해시 줄이 없다")
else()
  message(STATUS "통과: deps/ffmpeg.lock 해시 줄 ${n}개")
endif()
