# kcrypto_cavp 를 견본 요청에 돌려 응답이 기대 파일과 같은지 본다.
#   cmake -DTOOL=<kcrypto_cavp> -DREQ=<요청> -DEXPECT=<기대 응답> -DOUT=<응답> -P run_cavp.cmake
# 저장소 체크아웃이 core.autocrlf=true 면 기대 파일이 CRLF 로 풀리므로 줄바꿈을 맞춘 뒤 비교한다.
execute_process(COMMAND ${TOOL} ${REQ} ${OUT} RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "kcrypto_cavp 실패(rc=${rc})")
endif()
file(READ ${OUT} got)
file(READ ${EXPECT} want)
string(REPLACE "\r\n" "\n" got "${got}")
string(REPLACE "\r\n" "\n" want "${want}")
if(NOT got STREQUAL want)
  message(FATAL_ERROR "응답이 기대값(${EXPECT})과 다르다:\n${got}")
endif()
