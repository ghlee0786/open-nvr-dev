# 재생 엔진 · 재생 REST 시험. 합성 녹화(synth — 폴더의 *_test.cpp 가 아닌 .cpp)는 Media 시험도 쓴다.
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_glob(synth_srcs "*.cpp")
list(FILTER synth_srcs EXCLUDE REGEX "_test\\.cpp$")
add_library(nvr_playback_synth STATIC ${synth_srcs})
target_include_directories(nvr_playback_synth PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(nvr_playback_synth PUBLIC nvrstore PRIVATE unofficial::sqlite3::sqlite3)

nvr_server_test(nvrsrv_playback_test DEPS nvrsrv_playback nvr_playback_synth)
