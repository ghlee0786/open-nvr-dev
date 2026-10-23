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

# 무결성 시험 불일치를 ERROR 로 보는 빌드(PRD R17.1): Release 구성은 늘, 다른 구성은 KC_STRICT_INTEGRITY=ON 일 때.
# 시험 대상도 같은 식을 써서 기대값(strict · dev)을 맞춘다.
set(KC_STRICT_GENEX $<$<OR:$<CONFIG:Release>,$<BOOL:${KC_STRICT_INTEGRITY}>>:KC_STRICT_INTEGRITY>)

# 모듈 경계(공유 라이브러리) 하나를 만든다. 운영 kcrypto 와 시험 훅 모듈 kcrypto_testhooks 가 같은 소스를 쓴다.
function(kcrypto_add_module name)
  add_library(${name} SHARED
    src/entropy.cpp
    src/selftest.cpp
    src/integrity.cpp
    src/module.cpp)
  target_link_libraries(${name} PRIVATE kcrypto_algo)
  target_include_directories(${name} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_compile_definitions(${name} PRIVATE
    KCRYPTO_BUILD
    KC_MODULE_VERSION="${_kc_version}"
    KC_BUILD_ID="${_kc_build_id}"
    ${KC_STRICT_GENEX})
  set_target_properties(${name} PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
  if(WIN32)
    target_link_libraries(${name} PRIVATE bcrypt)
  else()
    target_link_libraries(${name} PRIVATE ${CMAKE_DL_LIBS})
  endif()
  add_dependencies(${name} kcrypto_integrity_gen)
  add_custom_command(TARGET ${name} POST_BUILD
    COMMAND kcrypto_integrity_gen $<TARGET_FILE:${name}> $<TARGET_FILE:${name}>.hmac
    COMMENT "${name} 무결성 기준값(.hmac) 기록"
    VERBATIM)
endfunction()

# 운영 모듈 — 시험 훅(kc_test_inject_failure)이 없다.
kcrypto_add_module(kcrypto)

# 시험 훅 모듈(PRD R17.1): 이름이 다른 DLL 이라 운영 kcrypto 와 섞이지 않는다. 상태기계 시험만 링크한다.
# NVR_TEST_HOOKS 는 cmake/ 의 빌드 옵션(release 프리셋은 OFF). 정의되지 않은 구성에서는 시험 빌드를 따른다.
if(NOT DEFINED NVR_TEST_HOOKS)
  set(NVR_TEST_HOOKS ${NVR_BUILD_TESTS})
endif()
if(NVR_TEST_HOOKS)
  kcrypto_add_module(kcrypto_testhooks)
  target_compile_definitions(kcrypto_testhooks PUBLIC NVR_TEST_HOOKS)
endif()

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
