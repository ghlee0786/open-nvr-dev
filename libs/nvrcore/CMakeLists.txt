# nvrcore — 공용 모델(JSON) · UUID · 시간 · 인코딩 · 로깅 · H.264/H.265 NAL 도구 · Media 프로토콜 프레이밍
find_package(nlohmann_json CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)

add_library(nvrcore STATIC
  src/types.cpp
  src/uuid.cpp
  src/time.cpp
  src/encoding.cpp
  src/legacy_hash.cpp
  src/nal.cpp
  src/log.cpp
  src/media_protocol.cpp
  src/dto.cpp
)
target_include_directories(nvrcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(nvrcore PUBLIC nlohmann_json::nlohmann_json spdlog::spdlog)
target_compile_features(nvrcore PUBLIC cxx_std_20)

if(NVR_BUILD_TESTS)
  add_subdirectory(tests)
endif()
