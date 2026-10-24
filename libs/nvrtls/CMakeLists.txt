# nvrtls — 전송 보호 경계 TlsProvider · 인증서 저장 CertStore(PRD R17.4, 계약 TLS).
# OpenSSL 3.5 LTS(vcpkg.json 에서 버전 고정)는 이 라이브러리 구현 안에만 있고 공개 헤더에는 OpenSSL 타입이 없다.
find_package(OpenSSL 3.5 REQUIRED)
find_package(asio CONFIG REQUIRED)

add_library(nvrtls STATIC
  src/ossl.cpp
  src/openssl_provider.cpp
  src/cert_store.cpp)
target_include_directories(nvrtls PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# asio::ssl 스트림을 쓰는 쪽(Media · 노드 간)도 OpenSSL 을 링크해야 하므로 PUBLIC. kcrypto 는 SecretBytes(kc_secure_zero).
target_link_libraries(nvrtls PUBLIC kcrypto asio::asio OpenSSL::SSL OpenSSL::Crypto)
target_compile_features(nvrtls PUBLIC cxx_std_20)

if(NVR_BUILD_TESTS)
  # 시험용 PKI(nvrtls/test_pki.h) — 운영 바이너리에 들어가지 않게 따로 둔다.
  add_library(nvrtls_testing STATIC src/test_pki.cpp)
  target_link_libraries(nvrtls_testing PUBLIC nvrtls)
  add_subdirectory(tests)
endif()
