-- 이중화 임대 · epoch 이력(PRD R7.2). 승격한 노드가 첫 쓰기로 남기고, 갈라진 꼬리를 가리는 기준(start_seq, R7.4)이 된다.
-- reason: bootstrap · failover · switchover · failback · reacquire · force. Standby 의 표(임대 기록)는 노드 로컬
-- cluster_state 의 lease.holder · lease.epoch 에 둔다.
CREATE TABLE IF NOT EXISTS epoch_history(
  epoch INTEGER PRIMARY KEY,
  node_id TEXT NOT NULL,
  start_seq INTEGER NOT NULL,
  started_us INTEGER NOT NULL,
  reason TEXT NOT NULL,
  prev_node TEXT);
