# 실행 파일 nvr-server(계약 10, PRD R14) — 영역 라이브러리(nvrsrv_*)를 모두 묶어 설정 · 수명을 맡는다.
# 영역 목록(NVR_SERVER_MODULES)은 모든 영역이 등록된 뒤 apps/nvr-server/CMakeLists.txt 가 링크한다.
nvr_server_glob(srcs "*.cpp")
add_executable(nvr-server ${srcs})
target_include_directories(nvr-server PRIVATE ${NVR_SERVER_SRC_DIR})
target_link_libraries(nvr-server PRIVATE nvrtls nvrintegrity nvrstore nvrcore kcrypto)
if(WIN32)
  target_link_libraries(nvr-server PRIVATE advapi32 ole32 oleaut32 ws2_32 iphlpapi crypt32 userenv)
endif()
