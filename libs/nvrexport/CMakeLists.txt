# nvrexport — 녹화 내보내기 로직(PRD R16 · R22.5, 작업 목록 E3). nvr-export CLI 와 서버 내보내기가 함께 쓴다. FFmpeg 없음.
#   mux_protocol : 서버 → nvr-export --mux-stdio 하위 프로세스의 표준 입력 형식 NVMX/1(E3-3).
#   plan         : 내보내기 구간을 파일로 나누는 규칙(공백 · 시간 · 크기)과 파일 이름(E3-4a).
#   nvrexport_mux: MP4 리먹스(mp4_muxer, FFmpeg — E3-4b). nvr-export 만 링크한다 — 서버(nvr-server · nvrsrv_*)는 링크하지 않는다(R22.5).
# 프레임 읽기(frame_source)는 E3-6 이 더한다.
find_package(nlohmann_json CONFIG REQUIRED)

add_library(nvrexport STATIC src/mux_protocol.cpp src/plan.cpp)
target_include_directories(nvrexport PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(nvrexport PUBLIC nvrcore nlohmann_json::nlohmann_json)
target_compile_features(nvrexport PUBLIC cxx_std_20)

nvr_import_ffmpeg()
if(TARGET FFmpeg::avformat)
  add_library(nvrexport_mux STATIC src/mp4_muxer.cpp)
  target_link_libraries(nvrexport_mux PUBLIC nvrexport PRIVATE FFmpeg::avformat FFmpeg::avcodec FFmpeg::avutil)
endif()

if(NVR_BUILD_TESTS)
  add_subdirectory(tests)
endif()
