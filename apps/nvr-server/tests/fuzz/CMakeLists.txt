# 퍼징 대상(신뢰할 수 없는 입력의 파서) — 대상마다 <대상>/fuzz.cpp 가 LLVMFuzzerTestOneInput 을 정의하고 <대상>/corpus/ 에 씨앗을 둔다.
# - 기본 빌드: 같은 진입 함수를 replay_main.cpp 로 묶어 씨앗 코퍼스(+ 저장소 안 시험 자료)를 한 번씩 재생하는 ctest
#   fuzz.<대상>.corpus(라벨 fuzz_corpus).
# - NVR_FUZZ=ON(fuzz 프리셋): libFuzzer + ASan 실행 파일 fuzz_<대상> 과 60초 실행 ctest fuzz.<대상>.run60(라벨 fuzz).
#   INSTRUMENT 로 준 파서 소스를 퍼징 실행 파일 안에서 다시 컴파일해 그 코드에만 계측을 건다 — 라이브러리 대상 자체에
#   플래그를 걸면 그 라이브러리를 쓰는 다른 실행 파일(nvr-server · 시험)까지 ASan · sancov 런타임이 필요해진다.
#   같은 심볼을 정의한 라이브러리 오브젝트는 링커가 끌어오지 않으므로 LIBS 를 그대로 링크해도 겹치지 않는다.
# 실행: fuzz 프리셋으로 구성 · 빌드한 뒤 `ctest -L fuzz`.
set(NVR_FUZZ_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(NVR_ONVIF_DATA ${CMAKE_SOURCE_DIR}/apps/nvr-server/tests/onvif/data)
set(NVR_SRV_SRC ${CMAKE_SOURCE_DIR}/apps/nvr-server/src)

if(NVR_FUZZ)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    set(NVR_FUZZ_FLAGS /fsanitize=fuzzer /fsanitize=address)
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(NVR_FUZZ_FLAGS -fsanitize=fuzzer,address)
  else()
    message(FATAL_ERROR "NVR_FUZZ 는 MSVC(/fsanitize=fuzzer) 또는 clang(-cl) 이 필요하다: ${CMAKE_CXX_COMPILER_ID}")
  endif()
  # MSVC ASan 런타임(clang_rt.asan_dynamic-x86_64.dll)은 cl.exe 옆에 있다 — 시험 실행 때 PATH 앞에 둔다.
  get_filename_component(NVR_FUZZ_RT_DIR ${CMAKE_CXX_COMPILER} DIRECTORY)
endif()

# nvr_fuzz_target(<대상> LIBS <링크 대상…> [INSTRUMENT <계측할 소스…>] [CORPUS <추가 씨앗 폴더…>])
function(nvr_fuzz_target name)
  cmake_parse_arguments(ARG "" "" "LIBS;INSTRUMENT;CORPUS" ${ARGN})
  set(corpus ${NVR_FUZZ_DIR}/${name}/corpus ${ARG_CORPUS})

  add_executable(fuzz_${name}_replay ${NVR_FUZZ_DIR}/replay_main.cpp ${NVR_FUZZ_DIR}/${name}/fuzz.cpp)
  target_link_libraries(fuzz_${name}_replay PRIVATE ${ARG_LIBS})
  add_test(NAME fuzz.${name}.corpus COMMAND fuzz_${name}_replay ${corpus})
  set_tests_properties(fuzz.${name}.corpus PROPERTIES TIMEOUT 120 LABELS fuzz_corpus)

  if(NVR_FUZZ)
    add_executable(fuzz_${name} ${NVR_FUZZ_DIR}/${name}/fuzz.cpp ${ARG_INSTRUMENT})
    target_link_libraries(fuzz_${name} PRIVATE ${ARG_LIBS})
    target_compile_options(fuzz_${name} PRIVATE ${NVR_FUZZ_FLAGS})
    if(MSVC)
      # 계측하지 않은 라이브러리 오브젝트와 섞으면 STL 컨테이너 주석 값이 달라 LNK2038 로 멈춘다 — 주석만 끈다
      # (힙 경계 · 해제 후 사용 검사는 그대로, std::vector · std::string 의 남는 용량 안쪽 접근만 못 잡는다).
      # VS 18 STL 은 std::optional 에도 주석을 단다(annotate_optional) — 같은 까닭으로 끈다.
      target_compile_definitions(fuzz_${name} PRIVATE _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION
                                 _DISABLE_OPTIONAL_ANNOTATION)
      target_link_options(fuzz_${name} PRIVATE /INCREMENTAL:NO)
    else()
      target_link_options(fuzz_${name} PRIVATE ${NVR_FUZZ_FLAGS})
    endif()
    # libFuzzer 는 첫 폴더에 새 입력을 쓴다 — 저장소의 씨앗 폴더를 더럽히지 않게 빌드 폴더를 앞에 둔다.
    set(work ${CMAKE_CURRENT_BINARY_DIR}/work/${name})
    file(MAKE_DIRECTORY ${work})
    add_test(NAME fuzz.${name}.run60 COMMAND fuzz_${name} -max_total_time=60 -timeout=10 -rss_limit_mb=2048 ${work} ${corpus})
    set_tests_properties(fuzz.${name}.run60 PROPERTIES TIMEOUT 180 LABELS fuzz
                         ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${NVR_FUZZ_RT_DIR}")
  endif()
endfunction()

nvr_fuzz_target(rtsp_response LIBS nvrsrv_rtsp INSTRUMENT ${NVR_SRV_SRC}/rtsp/rtsp_message.cpp ${NVR_SRV_SRC}/rtsp/auth.cpp)
nvr_fuzz_target(sdp LIBS nvrsrv_rtsp INSTRUMENT ${NVR_SRV_SRC}/rtsp/sdp.cpp ${CMAKE_SOURCE_DIR}/libs/nvrcore/src/nal.cpp)
nvr_fuzz_target(depacketizer LIBS nvrsrv_rtsp
  INSTRUMENT ${NVR_SRV_SRC}/rtsp/depacketizer.cpp ${CMAKE_SOURCE_DIR}/libs/nvrcore/src/nal.cpp)
nvr_fuzz_target(rtcp LIBS nvrsrv_rtsp INSTRUMENT ${NVR_SRV_SRC}/rtsp/rtcp.cpp)
nvr_fuzz_target(soap LIBS nvrsrv_onvif
  INSTRUMENT ${NVR_SRV_SRC}/onvif/soap.cpp ${NVR_SRV_SRC}/onvif/parsers.cpp
  CORPUS ${NVR_ONVIF_DATA}/axis ${NVR_ONVIF_DATA}/dahua ${NVR_ONVIF_DATA}/hikvision)
nvr_fuzz_target(ws_discovery LIBS nvrsrv_onvif
  INSTRUMENT ${NVR_SRV_SRC}/onvif/discovery.cpp ${NVR_SRV_SRC}/onvif/soap.cpp
  CORPUS ${NVR_ONVIF_DATA}/discovery)
nvr_fuzz_target(nvb_reader LIBS nvrstore INSTRUMENT ${CMAKE_SOURCE_DIR}/libs/nvrstore/src/block.cpp)
nvr_fuzz_target(media_framing LIBS nvrcore INSTRUMENT ${CMAKE_SOURCE_DIR}/libs/nvrcore/src/media_protocol.cpp)
nvr_fuzz_target(media_request LIBS nvrsrv_media
  INSTRUMENT ${NVR_SRV_SRC}/media/media_request.cpp ${CMAKE_SOURCE_DIR}/libs/nvrcore/src/media_protocol.cpp)
nvr_fuzz_target(media_ticket LIBS nvrsrv_media INSTRUMENT ${NVR_SRV_SRC}/media/ticket.cpp)
nvr_fuzz_target(rest_dto LIBS nvrcore INSTRUMENT ${CMAKE_SOURCE_DIR}/libs/nvrcore/src/dto.cpp)

# nvb_reader 씨앗(corpus/seed.nvb)을 다시 만드는 도구 — .nvb 형식이 바뀌면
#   cmake --build <빌드> --target fuzz_nvb_make_seed && <빌드>/bin/<구성>/fuzz_nvb_make_seed <저장소>/apps/nvr-server/tests/fuzz/nvb_reader/corpus/seed.nvb
add_executable(fuzz_nvb_make_seed EXCLUDE_FROM_ALL ${NVR_FUZZ_DIR}/nvb_reader/make_seed.cpp)
target_link_libraries(fuzz_nvb_make_seed PRIVATE nvrstore)
