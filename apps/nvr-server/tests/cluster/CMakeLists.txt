# 이중화 시험 — 한 프로세스 안에 노드 두 개(각자 Database · AuthService · ApiServer · 노드 간 리스너(mTLS) · ClusterService)와
# 증인(WitnessService)을 띄운다. 노드 인증서는 시험 PKI(nvrtls_testing). witness_test.cpp 는 증인(WitnessService ·
# WitnessClient) — 같은 witness.db 로 서비스를 다시 띄워 재시작을 흉내 낸다. cluster_config_test.cpp 는 설정 "cluster" 절
# 읽기(parseClusterConfig).
nvr_server_test(nvrsrv_cluster_test DEPS nvrsrv_cluster nvrtls_testing)
