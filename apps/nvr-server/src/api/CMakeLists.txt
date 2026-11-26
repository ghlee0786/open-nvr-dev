# REST 틀(ApiServer) · 핵심 관리 라우트(계약 5, PRD R12) — 라우트는 routes_*.cpp 에 파일 하나 함수 하나로 둔다.
# 영역(nvrsrv_*) 전부는 apps/nvr-server/CMakeLists.txt 가 모든 영역을 등록한 뒤 더 링크한다.
find_package(httplib CONFIG REQUIRED)
find_package(asio CONFIG REQUIRED)  # webhook 대상 이름 풀이(api/webhook.cpp)

nvr_server_module(api
  DEPS nvrsrv_auth nvrsrv_common httplib::httplib nvrtls nvrintegrity nvrstore nvrcore kcrypto asio::asio)
