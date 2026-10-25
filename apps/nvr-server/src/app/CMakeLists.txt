# 서버 조립(계약 10, PRD R14) — main.cpp 를 뺀 app/*.cpp 를 정적 라이브러리 nvrsrv_app 으로, 실행 파일 nvr-server 는
# main.cpp + nvrsrv_app 이다. 시험(tests/app)도 nvrsrv_app 을 링크해 조립 · 운영 명령을 프로세스 안에서 부른다.
# nvrsrv_app 은 nvr_server_module 로 등록하지 않는다 — 등록하면 nvrsrv_api 가 영역 전부를 링크할 때 nvrsrv_app 까지 끌어와
# 순환이 생긴다.
nvr_server_glob(srcs "*.cpp")
list(FILTER srcs EXCLUDE REGEX "/main\.cpp$")
add_library(nvrsrv_app STATIC ${srcs})
target_include_directories(nvrsrv_app PUBLIC ${NVR_SERVER_SRC_DIR})
target_link_libraries(nvrsrv_app PUBLIC nvrtls nvrintegrity nvrstore nvrcore kcrypto)
if(WIN32)
  target_link_libraries(nvrsrv_app PUBLIC advapi32 ole32 oleaut32 ws2_32 iphlpapi crypt32 userenv)
endif()

add_executable(nvr-server main.cpp)
target_link_libraries(nvr-server PRIVATE nvrsrv_app)

# 영역 목록(NVR_SERVER_MODULES)은 모든 영역이 등록된 뒤에야 다 찬다 — app 은 폴더 이름순으로 대부분의 영역보다 먼저
# 구성되므로, apps/nvr-server 폴더의 처리가 끝날 때 링크한다.
function(nvrsrv_app_link_modules)
  get_property(_modules GLOBAL PROPERTY NVR_SERVER_MODULES)
  target_link_libraries(nvrsrv_app PUBLIC ${_modules})
endfunction()
cmake_path(GET NVR_SERVER_SRC_DIR PARENT_PATH _nvr_server_dir)
cmake_language(DEFER DIRECTORY ${_nvr_server_dir} CALL nvrsrv_app_link_modules)
