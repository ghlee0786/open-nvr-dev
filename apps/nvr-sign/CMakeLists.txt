# nvr-sign — 제품 무결성 매니페스트 서명 도구(출시 머신 전용, PRD R21.8 · 작업 목록 O6). 형식은 src/main.cpp 머리 주석.
# 작업 목록은 tools/nvr-sign 이라 적었지만 루트 CMakeLists.txt 가 자동으로 넣는 곳은 libs/* · apps/* 뿐이라 여기에 둔다.
find_package(OpenSSL 3.5 REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

add_executable(nvr-sign src/main.cpp)
target_link_libraries(nvr-sign PRIVATE nvrcore nvr_buildinfo nlohmann_json::nlohmann_json OpenSSL::Crypto)
# 출시 키를 저장소 안 경로로 주면 거부한다.
target_compile_definitions(nvr-sign PRIVATE NVR_SIGN_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
