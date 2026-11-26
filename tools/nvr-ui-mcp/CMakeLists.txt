# nvr-ui MCP 서버(Python — 빌드할 것은 없다). Windows UI Automation 을 쓰므로 Windows 에서만 시험을 등록한다.
#   nvr_ui_mcp_tests  — 가짜 UIA 객체로 직렬화 · ref · 잠금 · 명령 변환(창 없음, scripts/check.ps1 에 들어간다)
#   nvr_ui_mcp_headed — 실제 nvr-client 창(라벨 headed). 화면 · 마우스가 필요해 기본 구성에는 넣지 않는다:
#                       cmake -DNVR_HEADED_TESTS=ON … 뒤 ctest -L headed. 화면이 없으면 SKIP 이 아니라 이유와 함께 실패한다.
if(NOT NVR_BUILD_TESTS OR NOT WIN32)
  return()
endif()

find_package(Python3 3.10 COMPONENTS Interpreter)
if(NOT Python3_Interpreter_FOUND)
  message(STATUS "nvr-ui-mcp: Python 3 을 찾지 못해 nvr_ui_mcp_tests 를 등록하지 않는다")
  return()
endif()

add_test(NAME nvr_ui_mcp_tests
  COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_CURRENT_SOURCE_DIR}/tests -v)
set_tests_properties(nvr_ui_mcp_tests PROPERTIES TIMEOUT 120 ENVIRONMENT "PYTHONIOENCODING=utf-8")

# check.ps1 은 ctest 를 라벨 perf 만 빼고 돌린다 — headed 를 늘 등록하면 화면 없는 검사가 실패하므로 켤 때만 등록한다.
option(NVR_HEADED_TESTS "실제 창 · 마우스를 쓰는 헤디드 시험을 ctest 에 등록한다(라벨 headed)" OFF)
if(NVR_HEADED_TESTS AND TARGET nvr-client)
  add_test(NAME nvr_ui_mcp_headed
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/headed_check.py $<TARGET_FILE:nvr-client>)
  # 헤디드 잠금(%LOCALAPPDATA%\nvr-dev\e2e.lock)을 기다릴 수 있어 넉넉히. 마우스를 쓰므로 다른 시험과 겹치지 않게.
  set_tests_properties(nvr_ui_mcp_headed PROPERTIES
    LABELS headed RUN_SERIAL TRUE TIMEOUT 900
    ENVIRONMENT "NVR_DEPS=${NVR_DEPS};PYTHONIOENCODING=utf-8")
endif()
