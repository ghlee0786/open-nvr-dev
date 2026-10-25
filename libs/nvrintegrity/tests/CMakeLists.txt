# IntegrityService 시험 — 실제 exe · dll 과 리소스 파일로 가짜 설치 폴더를 만들고 apps/nvr-sign 으로 서명한 뒤 검증한다.
# nvr-sign 은 apps/ 에서 이 디렉터리보다 늦게 만들어지지만 대상 이름은 생성 단계에서 풀린다.
# OpenSSL 은 format 1 매니페스트(nvr-sign 이 더는 만들지 않는다)를 시험이 직접 서명하는 데만 쓴다 — 라이브러리는 kcrypto 만 쓴다.
find_package(OpenSSL 3.5 REQUIRED)
nvr_glob_tests(nvrintegrity_test LIBS nvrintegrity nvrcore nlohmann_json::nlohmann_json OpenSSL::Crypto)
target_compile_definitions(nvrintegrity_test PRIVATE
  NVR_SIGN_EXE="$<TARGET_FILE:nvr-sign>"
  NVR_TEST_DLL_FILE="$<TARGET_FILE:kcrypto>"
  NVR_DEV_SIGNING_KEY="${PROJECT_SOURCE_DIR}/apps/nvr-sign/testdata/dev_signing_key.hex"
  # libs/kcrypto 의 KC_STRICT_GENEX 와 같은 식 — kc_module_info 가 strict 일 빌드인지 시험이 안다.
  $<$<OR:$<CONFIG:Release>,$<BOOL:${KC_STRICT_INTEGRITY}>>:KC_STRICT_INTEGRITY>)
add_dependencies(nvrintegrity_test nvr-sign)
