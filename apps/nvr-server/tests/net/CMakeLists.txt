# 접속 허용 · 차단 목록(V6) 시험 — 판정 함수 · 저장 · 감사 묶음, REST(TLS) 수락 훅 · Media 수락 지점(127.0.0.1 을 막아 본다).
find_package(asio CONFIG REQUIRED)

nvr_server_test(nvrsrv_net_test DEPS nvrsrv_net nvrsrv_api nvrsrv_selftest nvrsrv_media nvr_playback_synth asio::asio)
# 네트워크 시험 묶음(라벨 net) — scripts/check-parallel.ps1
set_property(DIRECTORY PROPERTY LABELS net)
