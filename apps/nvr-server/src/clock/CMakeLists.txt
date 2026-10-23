# 서버 시계 감시(ClockMonitor — SNTP 오차 측정 · system.clock_unsynced, PRD R2.4). 서버 배선 · /system/health 는 c25.
find_package(asio CONFIG REQUIRED)

nvr_server_module(clock
  SOURCES clock_monitor.cpp
  DEPS nvrcore asio::asio
)
