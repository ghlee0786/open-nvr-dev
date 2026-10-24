# IntegrityService 시험 — 실제 exe · dll 과 리소스 파일로 가짜 설치 폴더를 만들고 apps/nvr-sign 으로 서명한 뒤 검증한다.
# nvr-sign 은 apps/ 에서 이 디렉터리보다 늦게 만들어지지만 대상 이름은 생성 단계에서 풀린다.
nvr_glob_tests(nvrintegrity_test LIBS nvrintegrity nvrcore)
target_compile_definitions(nvrintegrity_test PRIVATE
  NVR_SIGN_EXE="$<TARGET_FILE:nvr-sign>"
  NVR_TEST_DLL_FILE="$<TARGET_FILE:kcrypto>"
  NVR_DEV_SIGNING_KEY="${PROJECT_SOURCE_DIR}/apps/nvr-sign/testdata/dev_signing_key.pem"
  NVR_TEST_RELEASE_KEY="${CMAKE_CURRENT_SOURCE_DIR}/data/test_release_key.pem"
  # libs/kcrypto 의 KC_STRICT_GENEX 와 같은 식 — kc_module_info 가 strict 일 빌드인지 시험이 안다.
  $<$<OR:$<CONFIG:Release>,$<BOOL:${KC_STRICT_INTEGRITY}>>:KC_STRICT_INTEGRITY>)
add_dependencies(nvrintegrity_test nvr-sign)
