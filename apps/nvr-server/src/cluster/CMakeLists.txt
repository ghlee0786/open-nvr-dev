# 관리(설정) 이중화 — 하트비트 · 임대 · 증인 · 자기 펜싱 · 승격 · oplog 복제 · 스냅숏 재동기(PRD R7.1 · R7.2 · R7.3).
# 노드 간 연결은 nvrtls(노드 인증서 mTLS, R7.9 · R17.4)로만 한다.
find_package(httplib CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)

nvr_server_module(cluster
  DEPS nvrsrv_db nvrsrv_api httplib::httplib unofficial::sqlite3::sqlite3 kcrypto nvrtls)
# 하트비트의 versions.sw(PRD R7.8)
target_compile_definitions(nvrsrv_cluster PRIVATE NVR_SW_VERSION="${PROJECT_VERSION}")
