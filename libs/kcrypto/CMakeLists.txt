# libs/kcrypto — KCMVP 대응 암호 모듈(PRD R1). 알고리즘은 외부 암호 라이브러리 없이 직접 구현한다.
option(KC_STRICT_INTEGRITY "무결성 시험이 틀리면 kc_init 을 실패시킨다(배포 빌드). 끄면 경고만" OFF)

set(_kc_gen_dir ${CMAKE_CURRENT_BINARY_DIR}/generated)

# 무결성 시험 기대값을 빌드 때 계산하는 도구 — 모듈과 같은 상수 표 · 같은 측정 함수로 만든다.
add_executable(kcrypto_integrity_gen
  src/integrity_gen.cpp
  src/integrity_mac.cpp
  src/tables.cpp
  src/sha256.cpp
  src/hmac.cpp
  src/secure_zero.cpp)
target_include_directories(kcrypto_integrity_gen PRIVATE include)
set_target_properties(kcrypto_integrity_gen PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/tools)
add_custom_command(
  OUTPUT ${_kc_gen_dir}/kc_integrity_value.h
  COMMAND ${CMAKE_COMMAND} -E make_directory ${_kc_gen_dir}
  COMMAND kcrypto_integrity_gen ${_kc_gen_dir}/kc_integrity_value.h
  DEPENDS kcrypto_integrity_gen
  COMMENT "kcrypto 무결성 기대값 생성"
  VERBATIM)

add_library(kcrypto STATIC
  src/aria.cpp
  src/lea.cpp
  src/ghash.cpp
  src/sha256.cpp
  src/hmac.cpp
  src/hmac_drbg.cpp
  src/tables.cpp
  src/entropy.cpp
  src/selftest.cpp
  src/integrity_mac.cpp
  src/integrity.cpp
  src/secure_zero.cpp
  src/module.cpp
  ${_kc_gen_dir}/kc_integrity_value.h)
target_include_directories(kcrypto
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${_kc_gen_dir})
if(WIN32)
  target_link_libraries(kcrypto PRIVATE bcrypt)
endif()
if(KC_STRICT_INTEGRITY)
  target_compile_definitions(kcrypto PRIVATE KC_STRICT_INTEGRITY)
endif()

add_executable(kcrypto_bench bench/kcrypto_bench.cpp)
target_link_libraries(kcrypto_bench PRIVATE kcrypto)

if(NVR_BUILD_TESTS)
  # 성능 목표 미달은 실패로 보지 않는다 — 출력만 남긴다.
  add_test(NAME kcrypto_bench_quick COMMAND kcrypto_bench --quick)
  set_tests_properties(kcrypto_bench_quick PROPERTIES TIMEOUT 60)
  add_subdirectory(tests)
endif()
