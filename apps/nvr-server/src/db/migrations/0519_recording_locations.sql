-- 녹화 위치 표(PRD R7.5 · H4-2) — 배정 의도가 아니라 실제로 녹화된 구간. 각 노드가 span 을 Active 에 올리고(POST /cluster/spans)
-- Active 가 기록한다(복제 대상). to_us NULL = 녹화 중. reason: active · dual · failover · switchover · fenced · force.
-- 번호 0519: 스키마 판 = 마이그레이션 최대 번호(0518 core2 S22 다음).
CREATE TABLE recording_locations(
  camera_id TEXT NOT NULL,
  stream INTEGER NOT NULL DEFAULT 0,
  node_id TEXT NOT NULL,
  from_us INTEGER NOT NULL,
  to_us INTEGER,
  reason TEXT NOT NULL,
  epoch INTEGER NOT NULL DEFAULT 0,
  reported_us INTEGER NOT NULL,
  PRIMARY KEY(camera_id, stream, node_id, from_us)
);
CREATE INDEX recording_locations_range ON recording_locations(camera_id, stream, from_us);
