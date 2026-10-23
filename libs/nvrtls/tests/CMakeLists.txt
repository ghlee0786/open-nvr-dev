nvr_glob_tests(nvrtls_test LIBS nvrtls_testing)
# 만료 인증서 같은 비정상 입력을 만들려고 구현 도구(src/ossl.h)를 쓴다.
target_include_directories(nvrtls_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
