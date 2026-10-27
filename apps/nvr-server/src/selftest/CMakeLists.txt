# 자체시험 모음(V8, PRD R21.7) — SelfTestRegistry(시동 · 하루 1회 · 관리자 요청)와 kcrypto · auth · audit · tls 제공자.
# 다른 영역은 selftest/provider.h(헤더만)로 자기 제공자를 낸다.
find_package(asio CONFIG REQUIRED)

nvr_server_module(selftest
  DEPS nvrsrv_auth nvrsrv_db nvrtls nvrcore kcrypto asio::asio)
