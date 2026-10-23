# nvr-deps 폴더를 찾는다: -DNVR_DEPS=… → 환경 변수 NVR_DEPS → 소스 폴더에서 위로 올라가며 nvr-deps.
# (하네스 작업은 <저장소>/.harness-worktrees/<id> 에서 돌므로 위로 찾아야 같은 폴더를 쓴다.)
# 구성: <deps>/vcpkg · <deps>/Qt/<ver>/msvc2022_64 · <deps>/ffmpeg(include · lib · bin) · <deps>/mediamtx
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
  file(GLOB _qt_dirs "${NVR_DEPS}/Qt/6.*/msvc2022_64")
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
function(nvr_import_ffmpeg)
  if(NOT NVR_FFMPEG_DIR OR TARGET FFmpeg::avcodec)
    return()
  endif()
  foreach(lib avcodec avformat avutil swscale swresample)
    add_library(FFmpeg::${lib} SHARED IMPORTED GLOBAL)
    file(GLOB _dll "${NVR_FFMPEG_DIR}/bin/${lib}-*.dll")
    set_target_properties(FFmpeg::${lib} PROPERTIES
      IMPORTED_IMPLIB "${NVR_FFMPEG_DIR}/lib/${lib}.lib"
      IMPORTED_LOCATION "${_dll}"
      INTERFACE_INCLUDE_DIRECTORIES "${NVR_FFMPEG_DIR}/include")
  endforeach()
endfunction()
