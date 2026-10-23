# ONVIF — SOAP · WS-Security · WS-Discovery · 기능 조사(probe) · discovery/probe 라우트(PRD R5)
find_package(asio CONFIG REQUIRED)
find_package(httplib CONFIG REQUIRED)
find_package(pugixml CONFIG REQUIRED)

nvr_server_module(onvif
  SOURCES soap.cpp parsers.cpp discovery.cpp probe.cpp onvif_manager.cpp
  DEPS nvrsrv_db nvrsrv_api kcrypto pugixml::pugixml httplib::httplib asio::asio)
