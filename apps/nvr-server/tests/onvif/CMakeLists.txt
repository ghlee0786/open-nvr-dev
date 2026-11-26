# ONVIF 시험 — 고정 샘플 XML(data/: Hikvision · Dahua · Axis 형, ProbeMatch)과 가짜 ONVIF 장치(httplib)
# 검색 설정(onvif.discovery)을 loadConfig 로 읽는 시험이 있어 서버 조립 라이브러리(nvrsrv_app — config.cpp 와 그것이 쓰는
# keys_platform 등)를 링크한다. config.cpp 만 따로 묶으면 config 가 새로 쓰는 함수가 생길 때마다 링크가 깨진다.
# SERIAL: PC 전역 자원(실제 멀티캐스트 239.255.255.250:3702)을 쓰는 시험 — 슬롯으로 나눌 수 없어 혼자 돈다.
nvr_server_test(nvrsrv_onvif_test DEPS nvrsrv_onvif nvrsrv_record nvrsrv_app nvrtls_testing
  SERIAL "OnvifDiscovery.MulticastDiscoverEndsWithinTimeout:OnvifDiscoveryTargets.MulticastFalseSendsNothingToGroup")
# 네트워크 시험 묶음(라벨 net) — scripts/check-parallel.ps1
set_property(DIRECTORY PROPERTY LABELS net)
