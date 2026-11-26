# 하위 프로세스 격리 시험(E3-1) — 도우미 nvr_sandbox_probe(build/bin)를 격리 안팎에서 띄워 막힘(10) · 됨(0)을 본다.
# 지금 격리는 Windows 만 있다(Linux 는 E3-2L) — Windows 에서만 등록한다.
if(WIN32)
  find_package(asio CONFIG REQUIRED)
  add_executable(nvr_sandbox_probe sandbox_probe.cpp)
  target_link_libraries(nvr_sandbox_probe PRIVATE ws2_32)

  nvr_server_test(nvrsrv_sandbox_test DEPS nvrsrv_sandbox asio::asio)
  target_compile_definitions(nvrsrv_sandbox_test PRIVATE NVR_SANDBOX_PROBE="$<TARGET_FILE:nvr_sandbox_probe>")
  add_dependencies(nvrsrv_sandbox_test nvr_sandbox_probe)
endif()
