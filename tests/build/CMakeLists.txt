# 빌드 기반 시험(작업 목록 O1 · O2 · O11): release 가드 · FFmpeg 고정 확인 · 빌드 정보 헤더 · VERSIONINFO.
add_test(NAME build.release_guard
  COMMAND ${CMAKE_COMMAND} -DNVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/release_guard_test.cmake)
add_test(NAME build.ffmpeg_lock
  COMMAND ${CMAKE_COMMAND} -DNVR_SOURCE_DIR=${PROJECT_SOURCE_DIR} -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ffmpeg_lock
          -P ${CMAKE_CURRENT_SOURCE_DIR}/ffmpeg_lock_test.cmake)
set_tests_properties(build.release_guard build.ffmpeg_lock PROPERTIES TIMEOUT 120)

# scripts/check.ps1 의 환경 점검(경로로 바뀐 _CL_ · CL 정리 · 빈 빌드 플래그 캐시 복구) — MSVC 빌드에서만 뜻이 있다.
if(WIN32)
  find_program(NVR_POWERSHELL NAMES powershell pwsh)
  if(NVR_POWERSHELL)
    add_test(NAME build.check_env
      COMMAND ${NVR_POWERSHELL} -NoProfile -ExecutionPolicy Bypass -File ${PROJECT_SOURCE_DIR}/scripts/check.ps1 -SelfTest)
    set_tests_properties(build.check_env PROPERTIES TIMEOUT 120)
  endif()
endif()

add_executable(nvr_buildinfo_test buildinfo_test.cpp)
target_link_libraries(nvr_buildinfo_test PRIVATE nvr_buildinfo GTest::gtest_main)
if(WIN32)
  target_link_libraries(nvr_buildinfo_test PRIVATE version)
endif()
# nvr-server 는 apps/ 에서 이미 만들어졌다(루트가 tests/ 를 마지막에 넣는다).
if(TARGET nvr-server)
  target_compile_definitions(nvr_buildinfo_test PRIVATE NVR_SERVER_EXE="$<TARGET_FILE:nvr-server>")
  add_dependencies(nvr_buildinfo_test nvr-server)
endif()
gtest_discover_tests(nvr_buildinfo_test DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 120)
