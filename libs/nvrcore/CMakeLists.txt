# nvrcore — 공용 모델(JSON) · UUID · 시간 · 인코딩 · 로깅 · H.264/H.265 NAL 도구 · Media 프로토콜 프레이밍
find_package(nlohmann_json CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)

# 빌드 정보 대상 nvr_buildinfo 와 exe/dll VERSIONINFO 는 여기서 정의한다 — 루트 CMakeLists.txt 를 고치지 않고
# project() 뒤에 처음 도는 공용 모듈이 nvrcore 이기 때문이다(앞선 libs/kcrypto 는 대상 이름으로만 링크하면 된다).
include(${PROJECT_SOURCE_DIR}/cmake/NvrBuildInfo.cmake)

nvr_glob_sources(srcs ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_library(nvrcore STATIC ${srcs})
target_include_directories(nvrcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(nvrcore PUBLIC nlohmann_json::nlohmann_json spdlog::spdlog)
target_compile_features(nvrcore PUBLIC cxx_std_20)

if(NVR_BUILD_TESTS)
  add_subdirectory(tests)
endif()
