# nvr-export 시험 — ffmpeg 로 만든 원시 H.264/H.265 → .nvb → nvr-export 실행 → avformat 으로 mp4 검사.
# nvr_test_support(계약 3)는 apps/nvr-server 에 있지만 대상 이름은 생성 단계에서 풀린다.
add_executable(nvr_export_test export_test.cpp)
target_link_libraries(nvr_export_test PRIVATE nvrexport nvrstore nvr_test_support FFmpeg::avformat FFmpeg::avcodec FFmpeg::avutil
                                              GTest::gtest_main)
target_compile_definitions(nvr_export_test PRIVATE NVR_EXPORT_EXE="$<TARGET_FILE:nvr-export>")
# 시험이 실행 파일을 돌리고, 같은 폴더(build/bin)에 복사된 FFmpeg DLL 을 쓴다.
add_dependencies(nvr_export_test nvr-export)
gtest_discover_tests(nvr_export_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 300)
