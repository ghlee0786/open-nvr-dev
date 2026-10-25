# 런타임 DLL 시험(cmake/NvrRuntimeDlls.cmake) — PATH 를 비운 환경에서 시험 exe 를 직접 돌려 DLL · Qt 플러그인을 옆에서 찾는지 본다.
# Qt 를 쓰는 클라이언트 시험(nvr_client_common_test) · FFmpeg 를 쓰는 시험(nvr_export_test) 각 1개. Windows 만(Linux 는 RUNPATH).
if(NOT WIN32)
  return()
endif()
find_program(NVR_POWERSHELL NAMES powershell pwsh)
if(NOT NVR_POWERSHELL OR NOT TARGET nvr_client_common_test OR NOT TARGET nvr_export_test)
  message(STATUS "runtime_dlls: PowerShell · nvr_client_common_test · nvr_export_test 가 모두 있어야 해 시험을 넣지 않는다")
  return()
endif()

add_test(NAME runtime_dlls.no_path
  COMMAND ${NVR_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_CURRENT_SOURCE_DIR}/run_without_path.ps1
          -QtExe $<TARGET_FILE:nvr_client_common_test> -QtFilter JsonUtil.RoundTrip
          -FFmpegExe $<TARGET_FILE:nvr_export_test> -FFmpegFilter ExportTest.ShreddedDekIsKeyMissingFailure)
set_tests_properties(runtime_dlls.no_path PROPERTIES TIMEOUT 300)
