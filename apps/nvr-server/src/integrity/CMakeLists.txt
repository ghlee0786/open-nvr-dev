# 무결성(PRD R21.7 · R21.8) — 설정 MAC(ConfigMacGuard) · nvr-server --reseal-config 본문 · 감사 키 도우미
find_package(nlohmann_json CONFIG REQUIRED)

nvr_server_module(integrity
  DEPS nvrsrv_db nvrsrv_auth nvrstore nvrintegrity nvrcore kcrypto nlohmann_json::nlohmann_json)
# 관리자 권한(토큰 상승) · 원격 세션 확인 — reseal_command.cpp
if(WIN32)
  target_link_libraries(nvrsrv_integrity PUBLIC advapi32 user32)
endif()
