# kcrypto_cavp 를 견본 요청에 돌려 응답이 기대 파일과 바이트 단위로 같은지 본다.
#   cmake -DTOOL=<kcrypto_cavp> -DREQ=<요청> -DEXPECT=<기대 응답> -DOUT=<응답> -P run_cavp.cmake
execute_process(COMMAND ${TOOL} ${REQ} ${OUT} RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "kcrypto_cavp 실패(rc=${rc})")
endif()
execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files ${OUT} ${EXPECT} RESULT_VARIABLE diff)
if(NOT diff EQUAL 0)
  file(READ ${OUT} got)
  message(FATAL_ERROR "응답이 기대값(${EXPECT})과 다르다:\n${got}")
endif()
