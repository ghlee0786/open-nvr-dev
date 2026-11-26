# nvr-export — .nvb 복호화 → MP4 리먹스(FFmpeg, 재인코딩 없음 — libs/nvrexport 의 nvrexport_mux) · 무결성 보고(계약 11) ·
#   서버 내보내기 하위 프로세스 --mux-stdio(NVMX/1, R22.5)
nvr_import_ffmpeg()
if(NOT NVR_FFMPEG_DIR OR NOT TARGET FFmpeg::avformat)
  message(FATAL_ERROR "nvr-export: FFmpeg 를 찾지 못했다(NVR_FFMPEG_DIR 이 비어 있다). "
                      "MP4 리먹스에 FFmpeg 공유 빌드가 필요하다 — <nvr-deps>/ffmpeg/include/libavcodec/avcodec.h 가 있는지, "
                      "NVR_DEPS(현재 \"${NVR_DEPS}\")가 맞는지 확인한다.")
endif()

add_executable(nvr-export src/main.cpp src/package.cpp)
target_link_libraries(nvr-export PRIVATE nvrexport_mux nvrstore nvrcore kcrypto FFmpeg::avformat FFmpeg::avcodec FFmpeg::avutil)
# 실행 파일만 복사해 가도 돌도록 FFmpeg DLL 을 옆에 둔다. avcodec DLL 은 swresample DLL 을 불러오지만
# 가져온 대상에는 그 의존이 없어 TARGET_RUNTIME_DLLS 에 빠지므로 따로 더한다.
add_custom_command(TARGET nvr-export POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:nvr-export>
          $<TARGET_FILE:FFmpeg::swresample> $<TARGET_FILE_DIR:nvr-export>
  COMMAND_EXPAND_LISTS)

if(NVR_BUILD_TESTS)
  add_subdirectory(tests)
endif()
