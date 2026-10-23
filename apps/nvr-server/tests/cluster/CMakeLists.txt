# 이중화 시험 — 한 프로세스 안에 노드 두 개(각자 Database · AuthService · ApiServer · ClusterService)를 띄운다.
find_package(asio CONFIG REQUIRED)

nvr_server_test(nvrsrv_cluster_test SOURCES cluster_test.cpp DEPS nvrsrv_cluster asio::asio)
