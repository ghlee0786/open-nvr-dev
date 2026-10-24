# libs/kcrypto — KCMVP 대응 암호 모듈(PRD R1 · R17). 알고리즘은 외부 암호 라이브러리 없이 직접 구현한다.
# 모듈 경계는 공유 라이브러리 kcrypto(kcrypto.dll / libkcrypto.so) 하나이고, kcrypto.h 의 C 함수만 내보낸다.
option(KC_STRICT_INTEGRITY "무결성 시험이 틀리면 kc_init 을 실패시킨다(검증 제출 빌드). 끄면 경고만" OFF)

set(_kc_version 0.1.0)  # 모듈 자체의 형상 버전(kc_module_info)
find_package(Git QUIET)
if(GIT_FOUND)
  execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --short=12 HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE _kc_build_id OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
if(NOT _kc_build_id)
  string(TIMESTAMP _kc_build_id "%Y%m%d" UTC)
endif()

# 알고리즘 구현(내보내지 않는 C++ 코드). 모듈 · 빌드 도구 · 시험 · 벤치가 같은 목적 파일을 쓴다.
add_library(kcrypto_algo OBJECT
  src/aria.cpp
  src/lea.cpp
  src/ghash.cpp
  src/sha256.cpp
  src/hmac.cpp
  src/hmac_drbg.cpp
  src/p256.cpp
  src/tables.cpp
  src/secure_zero.cpp
  src/integrity_mac.cpp)
target_include_directories(kcrypto_algo PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
set_target_properties(kcrypto_algo PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON)

# 빌드 후 단계 도구: 모듈 바이너리의 HMAC-SHA256 을 <모듈 파일>.hmac 으로 기록한다.
add_executable(kcrypto_integrity_gen src/integrity_gen.cpp)
target_link_libraries(kcrypto_integrity_gen PRIVATE kcrypto_algo)
set_target_properties(kcrypto_integrity_gen PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/tools)

add_library(kcrypto SHARED
  src/entropy.cpp
  src/selftest.cpp
  src/integrity.cpp
  src/module.cpp)
target_link_libraries(kcrypto PRIVATE kcrypto_algo)
target_include_directories(kcrypto PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_definitions(kcrypto PRIVATE
  KCRYPTO_BUILD
  KC_MODULE_VERSION="${_kc_version}"
  KC_BUILD_ID="${_kc_build_id}")
set_target_properties(kcrypto PROPERTIES
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON)
if(WIN32)
  target_link_libraries(kcrypto PRIVATE bcrypt)
else()
  target_link_libraries(kcrypto PRIVATE ${CMAKE_DL_LIBS})
endif()
if(KC_STRICT_INTEGRITY)
  target_compile_definitions(kcrypto PRIVATE KC_STRICT_INTEGRITY)
endif()
add_dependencies(kcrypto kcrypto_integrity_gen)
add_custom_command(TARGET kcrypto POST_BUILD
  COMMAND kcrypto_integrity_gen $<TARGET_FILE:kcrypto> $<TARGET_FILE:kcrypto>.hmac
  COMMENT "kcrypto 무결성 기준값(.hmac) 기록"
  VERBATIM)

add_executable(kcrypto_bench bench/kcrypto_bench.cpp)
target_link_libraries(kcrypto_bench PRIVATE kcrypto kcrypto_algo)

# 시험 벡터 도구(PRD R17.2): 요청 파일 → 응답 파일. 형식은 tools/kcrypto_cavp.cpp 머리 주석.
add_executable(kcrypto_cavp tools/kcrypto_cavp.cpp)
target_link_libraries(kcrypto_cavp PRIVATE kcrypto_algo)

if(NVR_BUILD_TESTS)
  # 성능 목표 미달은 실패로 보지 않는다 — 출력만 남긴다.
  add_test(NAME kcrypto_bench_quick COMMAND kcrypto_bench --quick)
  set_tests_properties(kcrypto_bench_quick PROPERTIES TIMEOUT 60)
  add_subdirectory(tests)
endif()
