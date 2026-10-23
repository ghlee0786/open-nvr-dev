# REST 틀(ApiServer) · 핵심 관리 라우트(계약 5, PRD R12)
find_package(httplib CONFIG REQUIRED)

nvr_server_module(api
  SOURCES api_server.cpp core_routes.cpp
  DEPS nvrsrv_auth nvrsrv_common httplib::httplib)
