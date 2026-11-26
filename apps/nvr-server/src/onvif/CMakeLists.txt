# ONVIF — SOAP · WS-Security · WS-Discovery · 기능 조사(probe) · discovery/probe 라우트(PRD R5)
find_package(asio CONFIG REQUIRED)
find_package(httplib CONFIG REQUIRED)
find_package(pugixml CONFIG REQUIRED)

nvr_server_module(onvif
  DEPS nvrsrv_db nvrsrv_api nvrsrv_rtsp nvrsrv_ingest nvrsrv_net kcrypto pugixml::pugixml httplib::httplib asio::asio)
if(WIN32)
  target_link_libraries(nvrsrv_onvif PUBLIC iphlpapi)  # identity_check.cpp arpMac(GetIpNetTable2)
endif()
