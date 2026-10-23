# 서버 시계 감시 시험 — 가짜 SNTP 서버(UDP)로 오차 측정 · 비동기화 판정을 본다.
nvr_server_test(nvrsrv_clock_test
  SOURCES clock_monitor_test.cpp
  DEPS nvrsrv_clock
)
