# 실행 파일 nvr-server(계약 10, PRD R14) — 영역 라이브러리(nvrsrv_*)를 모두 묶어 설정 · 수명을 맡는다.
add_executable(nvr-server main.cpp config.cpp server.cpp)
target_include_directories(nvr-server PRIVATE ${NVR_SERVER_SRC_DIR})
target_link_libraries(nvr-server PRIVATE
  nvrsrv_api nvrsrv_auth nvrsrv_cluster nvrsrv_common nvrsrv_db nvrsrv_ingest nvrsrv_live nvrsrv_media
  nvrsrv_onvif nvrsrv_playback nvrsrv_record nvrsrv_rtsp
  nvrstore nvrcore kcrypto)
