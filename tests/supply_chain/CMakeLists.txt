# 공급망 시험(작업 목록 O9 · O10 · O3): scripts/sbom.ps1 · vuln-scan.ps1 · configuration.ps1.
# 네트워크 없이 fixtures/ 의 고정 입력(vcpkg 산출물 · osv-scanner 결과 · VEX)으로 돈다.
find_program(NVR_POWERSHELL NAMES powershell pwsh)
if(NOT NVR_POWERSHELL)
  message(STATUS "PowerShell 이 없어 공급망 시험을 넣지 않는다")
  return()
endif()

set(_sc_script ${CMAKE_CURRENT_SOURCE_DIR}/supply_chain_test.ps1)
set(_sc_cases
  sbom_fields sbom_components sbom_missing_field
  vuln_gate_fail vuln_vex_pass vuln_no_scanner vex_repo_valid)
# 출시 형상 표 · 실제 빌드 트리 SBOM 은 Windows 출시물(.exe · .dll · .pdb · Authenticode)을 검사한다 — 출시 구성은
# Windows 이고 Linux 패키지용 검사는 Linux 패키징 때 더한다.
if(WIN32)
  list(APPEND _sc_cases configuration_forbidden configuration_table)
endif()
set(_sc_tests)
foreach(case IN LISTS _sc_cases)
  add_test(NAME supply_chain.${case}
    COMMAND ${NVR_POWERSHELL} -NoProfile -ExecutionPolicy Bypass -File ${_sc_script}
            -Case ${case} -Work ${CMAKE_CURRENT_BINARY_DIR}/work/${case})
  list(APPEND _sc_tests supply_chain.${case})
endforeach()

# 이 빌드 트리의 실제 vcpkg 산출물 + deps/sbom — cpe-map.json 이 실제 포트를 덮고 필드 누락이 없는지 본다.
if(WIN32 AND TARGET nvr-server)
  set(_sc_qt_args)
  file(GLOB _sc_qt_sbom LIST_DIRECTORIES true "${NVR_DEPS}/Qt/6.*/msvc2022_64/sbom")
  if(_sc_qt_sbom)
    list(GET _sc_qt_sbom -1 _sc_qt_sbom)
    set(_sc_qt_args -QtSbomDir ${_sc_qt_sbom})
  endif()
  add_test(NAME supply_chain.sbom_build_tree
    COMMAND ${NVR_POWERSHELL} -NoProfile -ExecutionPolicy Bypass -File ${_sc_script}
            -Case sbom_build_tree -Work ${CMAKE_CURRENT_BINARY_DIR}/work/sbom_build_tree
            -BuildDir ${CMAKE_BINARY_DIR} -ComponentDir $<TARGET_FILE_DIR:nvr-server> ${_sc_qt_args})
  set_tests_properties(supply_chain.sbom_build_tree PROPERTIES SKIP_RETURN_CODE 77)
  list(APPEND _sc_tests supply_chain.sbom_build_tree)
endif()
# 사례마다 powershell 을 여러 번 띄운다 — 다른 빌드와 함께 돌면 한 사례가 40초 가까이 걸려 여유를 둔다.
set_tests_properties(${_sc_tests} PROPERTIES TIMEOUT 300 LABELS supply_chain)
