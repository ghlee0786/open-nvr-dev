# nvrintegrity — 제품 무결성 매니페스트 검증 IntegrityService(PRD R21.7 · R21.8, 작업 목록 O6).
# 서명 생성은 apps/nvr-sign(출시 머신 전용, OpenSSL). 이 라이브러리는 검증만 하고 암호 연산은 kcrypto C API 로만 한다.
find_package(nlohmann_json CONFIG REQUIRED)

# 출시 키 공개키(0x04 || x || y 의 hex 130자). 개인키는 저장소 밖 출시 머신에만 있으므로 공개키도 출시 머신이 구성할 때 준다:
#   openssl ec -in <출시 키.pem> -pubout -outform DER | tail -c 65 | xxd -p -c 65
# 비어 있으면 개발 키만 내장된다 — strict(Release) 빌드는 어떤 매니페스트도 받지 않는다.
set(NVR_RELEASE_SIGN_PUBKEY "" CACHE STRING "제품 무결성 매니페스트 출시 서명 키의 공개키(비압축 P-256, hex 130자)")
string(LENGTH "${NVR_RELEASE_SIGN_PUBKEY}" _nvr_release_pub_len)
if(NVR_RELEASE_SIGN_PUBKEY AND (NOT NVR_RELEASE_SIGN_PUBKEY MATCHES "^04[0-9a-f]+$" OR NOT _nvr_release_pub_len EQUAL 130))
  message(FATAL_ERROR "NVR_RELEASE_SIGN_PUBKEY 는 04 로 시작하는 소문자 hex 130자여야 한다")
endif()
if(NVR_PRESET STREQUAL "release" AND NOT NVR_RELEASE_SIGN_PUBKEY)
  message(WARNING "NVR_RELEASE_SIGN_PUBKEY 가 비어 있다 — 이 출시 빌드는 무결성 검증을 통과할 수 없다")
endif()

add_library(nvrintegrity STATIC src/integrity_service.cpp)
target_include_directories(nvrintegrity PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(nvrintegrity PUBLIC kcrypto PRIVATE nvrcore nvr_buildinfo nlohmann_json::nlohmann_json)
target_compile_definitions(nvrintegrity PRIVATE NVR_RELEASE_SIGN_PUBKEY="${NVR_RELEASE_SIGN_PUBKEY}")
target_compile_features(nvrintegrity PUBLIC cxx_std_20)

if(NVR_BUILD_TESTS)
  add_subdirectory(tests)
endif()
