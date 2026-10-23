find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

# 알고리즘 KAT(ECDH · ECDSA 검증 · KBKDF 포함) · C API · AeadContext · CSP 제로화 · 무결성. 알고리즘 C++ 클래스는 모듈이 내보내지 않으므로
# 같은 목적 파일(kcrypto_algo)을 직접 링크하고, C API 는 운영 공유 라이브러리 kcrypto 로 부른다.
add_executable(kcrypto_test
  test_aria.cpp
  test_lea.cpp
  test_gcm.cpp
  test_hash.cpp
  test_drbg.cpp
  test_api.cpp
  test_ecdh.cpp
  test_ecdsa.cpp
  test_kbkdf.cpp
  test_secret_bytes.cpp
  test_zeroize.cpp
  test_integrity.cpp)
# nvr_buildinfo: kc_module_info 의 빌드 식별자가 제품 버전 · 빌드 번호 · 커밋과 같은지 본다.
target_link_libraries(kcrypto_test PRIVATE kcrypto kcrypto_algo nvr_buildinfo GTest::gtest_main ${CMAKE_DL_LIBS})
# 모듈과 같은 식 — 시험이 strict · dev 기대값을 고른다.
target_compile_definitions(kcrypto_test PRIVATE ${KC_STRICT_GENEX})
gtest_discover_tests(kcrypto_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)

# 시험 벡터 도구(kcrypto_cavp)가 공개 벡터 견본에 대해 기대 응답을 그대로 쓰는지.
#   sample: 블록마다 ALG 줄(모든 알고리즘) · HMAC_DRBG · SigVer: NIST CAVP 원문 형식(머리 줄 · CAVP 이름 · 파일 이름으로 ALG)
foreach(_kc_sample sample HMAC_DRBG SigVer)
  add_test(NAME kcrypto_cavp_${_kc_sample}
    COMMAND ${CMAKE_COMMAND}
      -DTOOL=$<TARGET_FILE:kcrypto_cavp>
      -DREQ=${CMAKE_CURRENT_SOURCE_DIR}/cavp/${_kc_sample}.req
      -DEXPECT=${CMAKE_CURRENT_SOURCE_DIR}/cavp/${_kc_sample}.rsp
      -DOUT=${CMAKE_CURRENT_BINARY_DIR}/cavp_${_kc_sample}.rsp
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cavp/run_cavp.cmake)
  set_tests_properties(kcrypto_cavp_${_kc_sample} PROPERTIES TIMEOUT 60)
endforeach()

# 상태기계 — 실패 주입 훅이 있는 kcrypto_testhooks 에만 링크한다(운영 kcrypto 에는 훅이 없다). 주입이 다른 시험의
# 프로세스 상태와 섞이지 않게 실행 파일을 따로 둔다.
if(TARGET kcrypto_testhooks)
  add_executable(kcrypto_state_test test_state.cpp)
  target_link_libraries(kcrypto_state_test PRIVATE kcrypto_testhooks GTest::gtest_main)
  gtest_discover_tests(kcrypto_state_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)
endif()

# 모듈 경계(PRD R17.1): 운영 모듈이 내보내는 심볼 = kcrypto.h 의 KC_API 함수 목록(C++ 심볼 · 시험 훅 없음),
# 시험 훅 문자열도 바이너리에 없다. Windows 는 dumpbin /exports, 그 밖은 nm -D.
if(MSVC)
  get_filename_component(_kc_linker_dir "${CMAKE_LINKER}" DIRECTORY)
  find_program(KC_DUMPBIN dumpbin HINTS "${_kc_linker_dir}")
  set(_kc_symtool "${KC_DUMPBIN}")
else()
  find_program(KC_NM nm)
  set(_kc_symtool "${KC_NM}")
endif()
if(_kc_symtool)
  add_test(NAME kcrypto_module_exports
    COMMAND ${CMAKE_COMMAND}
      -DMODE=exports
      -DTOOL=${_kc_symtool}
      -DMODULE=$<TARGET_FILE:kcrypto>
      -DHEADER=${CMAKE_CURRENT_SOURCE_DIR}/../include/kcrypto/kcrypto.h
      -P ${CMAKE_CURRENT_SOURCE_DIR}/check_module.cmake)
  set_tests_properties(kcrypto_module_exports PROPERTIES TIMEOUT 120)

  # 서버 · nvr-export 가 같은 모듈 파일을 동적으로 불러오는지(의존 목록). 두 대상은 apps/ 에서 이 디렉터리보다
  # 늦게 만들어지므로, 최상위 디렉터리 처리가 끝날 때 있는 것만 시험에 넣는다.
  if(MSVC)
    function(_kcrypto_add_dependents_test tool script)
      foreach(_app nvr-server nvr-export)
        if(TARGET ${_app})
          add_test(NAME kcrypto_module_loaded_by_${_app}
            COMMAND ${CMAKE_COMMAND}
              -DMODE=dependents
              -DTOOL=${tool}
              -DMODULE=$<TARGET_FILE:kcrypto>
              -DAPP=$<TARGET_FILE:${_app}>
              -P ${script})
          set_tests_properties(kcrypto_module_loaded_by_${_app} PROPERTIES TIMEOUT 120)
        endif()
      endforeach()
    endfunction()
    cmake_language(EVAL CODE
      "cmake_language(DEFER DIRECTORY \"${CMAKE_SOURCE_DIR}\" CALL _kcrypto_add_dependents_test \"${_kc_symtool}\" \"${CMAKE_CURRENT_SOURCE_DIR}/check_module.cmake\")")
  endif()
endif()
