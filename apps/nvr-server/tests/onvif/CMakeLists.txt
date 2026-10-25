# ONVIF 시험 — 고정 샘플 XML(data/: Hikvision · Dahua · Axis 형, ProbeMatch)과 가짜 ONVIF 장치(httplib)
# app/config.cpp 는 실행 파일에만 들어가므로 검색 설정(onvif.discovery)을 loadConfig 로 읽는 시험을 위해 같이 묶는다.
nvr_server_test(nvrsrv_onvif_test SOURCES ${NVR_SERVER_SRC_DIR}/app/config.cpp DEPS nvrsrv_onvif nvrsrv_record)
