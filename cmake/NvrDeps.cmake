# 빌드 옵션 · release 프리셋 검사(project() 앞) · 모듈이 쓰는 glob 도우미 · FFmpeg 고정 확인.
include(${CMAKE_CURRENT_LIST_DIR}/NvrOptions.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/NvrGlob.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/NvrFFmpegLock.cmake)
get_filename_component(NVR_FFMPEG_LOCK "${CMAKE_CURRENT_LIST_DIR}/../deps/ffmpeg.lock" ABSOLUTE)

# nvr-deps 폴더를 찾는다: -DNVR_DEPS=… → 환경 변수 NVR_DEPS → 소스 폴더에서 위로 올라가며 nvr-deps.
# (하네스 작업은 <저장소>/.harness-worktrees/<id> 에서 돌므로 위로 찾아야 같은 폴더를 쓴다.)
# 구성: <deps>/vcpkg · <deps>/Qt/<ver>/msvc2022_64(Linux 는 gcc_64) · <deps>/ffmpeg(include · lib · bin) · <deps>/mediamtx
# CI 와 새 PC 는 scripts/ci/setup-deps.ps1 · setup-deps.sh 로 이 배치를 만든다(docs/ci/README.md).
if(NOT NVR_DEPS AND DEFINED ENV{NVR_DEPS})
  set(NVR_DEPS "$ENV{NVR_DEPS}")
endif()
if(NOT NVR_DEPS)
  set(_dir "${CMAKE_CURRENT_LIST_DIR}/..")
  foreach(_i RANGE 5)
    get_filename_component(_dir "${_dir}/.." ABSOLUTE)
    if(EXISTS "${_dir}/nvr-deps")
      set(NVR_DEPS "${_dir}/nvr-deps")
      break()
    endif()
  endforeach()
endif()
set(NVR_DEPS "${NVR_DEPS}" CACHE PATH "외부 의존 폴더(vcpkg · Qt · ffmpeg)")

if(NVR_DEPS AND NOT CMAKE_TOOLCHAIN_FILE AND EXISTS "${NVR_DEPS}/vcpkg/scripts/buildsystems/vcpkg.cmake")
  set(CMAKE_TOOLCHAIN_FILE "${NVR_DEPS}/vcpkg/scripts/buildsystems/vcpkg.cmake" CACHE FILEPATH "")
endif()

if(NVR_DEPS)
  # project() 앞이라 WIN32 가 아직 없다 — 호스트로 고른다(교차 컴파일은 하지 않는다).
  if(CMAKE_HOST_WIN32)
    set(_qt_arch msvc2022_64)
  else()
    set(_qt_arch gcc_64)
  endif()
  file(GLOB _qt_dirs "${NVR_DEPS}/Qt/6.*/${_qt_arch}")
  if(_qt_dirs)
    list(SORT _qt_dirs)
    list(GET _qt_dirs -1 NVR_QT_DIR)
    list(APPEND CMAKE_PREFIX_PATH "${NVR_QT_DIR}")
  endif()
  if(EXISTS "${NVR_DEPS}/ffmpeg/include/libavcodec/avcodec.h")
    set(NVR_FFMPEG_DIR "${NVR_DEPS}/ffmpeg")
  endif()
endif()

# FFmpeg(LGPL 공유 빌드)을 FFmpeg::avcodec · avformat · avutil · swscale 대상으로 노출한다.
# 대상을 만들기 전에 deps/ffmpeg.lock 과 해시를 맞춰 본다 — 다르면 구성이 멈춘다(PRD R22.5).
function(nvr_import_ffmpeg)
  if(NOT NVR_FFMPEG_DIR OR TARGET FFmpeg::avcodec)
    return()
  endif()
  if(WIN32)
    nvr_verify_ffmpeg_lock("${NVR_FFMPEG_LOCK}" "${NVR_FFMPEG_DIR}")
  else()
    nvr_verify_ffmpeg_lock("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../deps/ffmpeg-linux.lock" "${NVR_FFMPEG_DIR}")
  endif()
  foreach(lib avcodec avformat avutil swscale swresample)
    add_library(FFmpeg::${lib} SHARED IMPORTED GLOBAL)
    if(WIN32)
      file(GLOB _dll "${NVR_FFMPEG_DIR}/bin/${lib}-*.dll")
      set_target_properties(FFmpeg::${lib} PROPERTIES
        IMPORTED_IMPLIB "${NVR_FFMPEG_DIR}/lib/${lib}.lib"
        IMPORTED_LOCATION "${_dll}")
    else()
      # lib<이름>.so 는 판 붙은 파일로의 심볼릭 링크다. 링크된 파일에는 SONAME(lib<이름>.so.<판>)이 기록된다.
      # 빌드 트리 RUNPATH 의 이 lib 폴더로 링크 때는 avcodec → swresample 같은 간접 의존도 찾지만, 실행 때는
      # RUNPATH 가 간접 의존에 쓰이지 않고 BtbN .so 에는 RUNPATH 가 없어 LD_LIBRARY_PATH 가 필요하다(scripts/check.sh).
      set_target_properties(FFmpeg::${lib} PROPERTIES
        IMPORTED_LOCATION "${NVR_FFMPEG_DIR}/lib/lib${lib}.so")
    endif()
    set_target_properties(FFmpeg::${lib} PROPERTIES
      INTERFACE_INCLUDE_DIRECTORIES "${NVR_FFMPEG_DIR}/include")
  endforeach()
endfunction()

# Windows: 실행 파일 출력 폴더마다 런타임 DLL · Qt 플러그인을 복사한다(구성 끝에 지연 실행).
include(${CMAKE_CURRENT_LIST_DIR}/NvrRuntimeDlls.cmake)
