# ONVIF 시험 — 고정 샘플 XML(data/: Hikvision · Dahua · Axis 형, ProbeMatch)과 가짜 ONVIF 장치(httplib)
# app/config.cpp 는 실행 파일에만 들어가므로 검색 설정(onvif.discovery)을 loadConfig 로 읽는 시험을 위해 같이 묶는다.
# SERIAL: PC 전역 자원(실제 멀티캐스트 239.255.255.250:3702)을 쓰는 시험 — 슬롯으로 나눌 수 없어 혼자 돈다.
nvr_server_test(nvrsrv_onvif_test SOURCES ${NVR_SERVER_SRC_DIR}/app/config.cpp DEPS nvrsrv_onvif nvrsrv_record
  SERIAL "OnvifDiscovery.MulticastDiscoverEndsWithinTimeout:OnvifDiscoveryTargets.MulticastFalseSendsNothingToGroup")
# 네트워크 시험 묶음(라벨 net) — scripts/check-parallel.ps1
set_property(DIRECTORY PROPERTY LABELS net)
