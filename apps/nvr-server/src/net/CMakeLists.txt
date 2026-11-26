# 접속 허용 · 차단 목록(netfilter, 인증 기준 대조 V6) — 판정 · 저장 · 로컬 복구 명령(admin netfilter off)
find_package(asio CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

nvr_server_module(net
  DEPS nvrsrv_db nvrsrv_auth nvrsrv_integrity nvrstore nvrcore asio::asio nlohmann_json::nlohmann_json)
