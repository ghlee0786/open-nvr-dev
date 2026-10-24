# 인증 형상 문서 · 변경 분류 시험(작업 목록 O5 · O18). PowerShell 스크립트라 PowerShell 이 있을 때만 넣는다.
find_program(NVR_POWERSHELL NAMES powershell pwsh)
if(NOT NVR_POWERSHELL)
  message(STATUS "cert_classify: PowerShell 이 없어 시험을 넣지 않는다")
  return()
endif()

add_test(NAME cert.classify
  COMMAND ${NVR_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_CURRENT_SOURCE_DIR}/run_classify_test.ps1
          -Root ${PROJECT_SOURCE_DIR} -Work ${CMAKE_CURRENT_BINARY_DIR}/work)
add_test(NAME cert.docs
  COMMAND ${NVR_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_CURRENT_SOURCE_DIR}/run_docs_test.ps1 -Root ${PROJECT_SOURCE_DIR})
set_tests_properties(cert.classify cert.docs PROPERTIES TIMEOUT 120)
