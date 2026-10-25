# ONVIF 더미 카메라 시뮬레이터(Python 표준 라이브러리만) — 빌드할 것은 없고, Python 이 있으면 통합 시험을 ctest 에 등록한다.
# 시험은 nvr-deps 의 mediamtx · ffmpeg 를 쓴다(없으면 건너뛰지 않고 실패한다).
if(NOT NVR_BUILD_TESTS)
  return()
endif()

find_package(Python3 3.10 COMPONENTS Interpreter)
if(NOT Python3_Interpreter_FOUND)
  message(STATUS "onvif-sim: Python 3 을 찾지 못해 onvif_sim_tests 를 등록하지 않는다")
  return()
endif()

add_test(NAME onvif_sim_tests
  COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_CURRENT_SOURCE_DIR}/tests -v)
# 처음 실행 때는 setup(시험용 영상 인코딩)이 함께 돌고, 바쁜 PC 에서는 2분을 넘기기도 한다.
# 포트는 고정하지 않는다 — 시험이 portslot 의 빈 블록을 잠가 그 첫 포트를 --port-base 로 주고, tests/cameras_test.json 의
# 포트 오프셋을 더해 띄운다(ctest 병렬 실행 · 다른 작업 트리의 동시 검사 대비).
set_tests_properties(onvif_sim_tests PROPERTIES
  TIMEOUT 900
  LABELS net  # 네트워크 시험 묶음 — scripts/check-parallel.ps1
  ENVIRONMENT "NVR_DEPS=${NVR_DEPS};PYTHONIOENCODING=utf-8")
