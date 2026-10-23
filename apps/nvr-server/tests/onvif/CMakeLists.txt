# ONVIF 시험 — 고정 샘플 XML(data/: Hikvision · Dahua · Axis 형, ProbeMatch)과 가짜 ONVIF 장치(httplib)
nvr_server_test(nvrsrv_onvif_test
  SOURCES soap_test.cpp parsers_test.cpp discovery_test.cpp probe_test.cpp
  DEPS nvrsrv_onvif)
