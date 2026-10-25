# 포트 슬롯 PowerShell 모듈(scripts/lib/NvrPortSlot.psm1) 시험 — 여러 powershell 프로세스 사이의 배타성 · 상속 · 보관 프로세스,
# Python 이 있으면 tools/onvif-sim/portslot.py 와의 교차 배타성 · 오프셋 표 일치까지 본다. 잠금 폴더는 임시 폴더라 실제 슬롯을 쓰지 않는다.
if(NOT WIN32)
  return()
endif()
find_program(NVR_POWERSHELL NAMES powershell pwsh)
if(NOT NVR_POWERSHELL)
  message(STATUS "portslot: PowerShell 이 없어 시험을 넣지 않는다")
  return()
endif()

set(_portslot_args -Root ${PROJECT_SOURCE_DIR})
find_package(Python3 3.10 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  list(APPEND _portslot_args -Python ${Python3_EXECUTABLE})
endif()
add_test(NAME portslot.powershell
  COMMAND ${NVR_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_CURRENT_SOURCE_DIR}/run_portslot_test.ps1 ${_portslot_args})
# 보관 프로세스 시험은 계약대로 시작 후 30초 유예 · 2초 간격 확인을 기다린다.
set_tests_properties(portslot.powershell PROPERTIES TIMEOUT 300)
