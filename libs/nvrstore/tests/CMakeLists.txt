# TempDir 은 apps/nvr-server/tests/support 의 nvr_test_support(계약 3)를 쓴다 — 대상 이름은 생성 단계에서 풀린다.
nvr_glob_tests(nvrstore_test LIBS nvrstore nvr_test_support)
# 시험 자료(옛 판이 쓴 kdf 0x80 표본 .nvb 등 — data/legacy-kdf/README.md)
target_compile_definitions(nvrstore_test PRIVATE NVRSTORE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
