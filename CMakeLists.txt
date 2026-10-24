cmake_minimum_required(VERSION 3.25)

# 외부 의존(Qt · FFmpeg · vcpkg)은 저장소 밖 nvr-deps 폴더에 둔다 — cmake/NvrDeps.cmake 참고.
include(${CMAKE_CURRENT_LIST_DIR}/cmake/NvrDeps.cmake)

project(nvr VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus /MP)
  add_compile_definitions(_WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

option(NVR_BUILD_CLIENT "Qt 클라이언트를 빌드한다(Qt 가 있어야 한다)" ON)
option(NVR_BUILD_TESTS "단위 테스트를 빌드한다" ON)

if(NVR_BUILD_TESTS)
  enable_testing()
  find_package(GTest CONFIG REQUIRED)
  include(GoogleTest)
endif()

# 모듈은 자기 폴더의 CMakeLists.txt 만 가진다 — 새 모듈을 더할 때 이 파일을 고치지 않는다.
# libs/* 먼저(서로 의존할 수 있으니 이름순), 그다음 apps/*.
file(GLOB _nvr_libs LIST_DIRECTORIES true ${CMAKE_CURRENT_SOURCE_DIR}/libs/*)
list(SORT _nvr_libs)
foreach(dir IN LISTS _nvr_libs)
  if(EXISTS ${dir}/CMakeLists.txt)
    add_subdirectory(${dir})
  endif()
endforeach()

file(GLOB _nvr_apps LIST_DIRECTORIES true ${CMAKE_CURRENT_SOURCE_DIR}/apps/*)
list(SORT _nvr_apps)
foreach(dir IN LISTS _nvr_apps)
  if(EXISTS ${dir}/CMakeLists.txt)
    add_subdirectory(${dir})
  endif()
endforeach()

# 개발 · 시험 도구(tools/*) — 제품에 들어가지 않는다.
file(GLOB _nvr_tools LIST_DIRECTORIES true ${CMAKE_CURRENT_SOURCE_DIR}/tools/*)
list(SORT _nvr_tools)
foreach(dir IN LISTS _nvr_tools)
  if(EXISTS ${dir}/CMakeLists.txt)
    add_subdirectory(${dir})
  endif()
endforeach()

if(NVR_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt)
  add_subdirectory(tests)
endif()
