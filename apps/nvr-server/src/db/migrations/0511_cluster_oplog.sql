-- 이중화 oplog 확장(PRD R7.4 · U-019 H2 C1). 항목마다 쓴 노드의 마이그레이션 판 · 보안/일반 분류 · 재기록 출처(origin,
-- "node:epoch:seq")를 단다. 옛 판이 남긴 항목은 판 0 · normal · NULL 로 읽힌다.
ALTER TABLE oplog ADD COLUMN schema_version INTEGER NOT NULL DEFAULT 0;
ALTER TABLE oplog ADD COLUMN class TEXT NOT NULL DEFAULT 'normal';
ALTER TABLE oplog ADD COLUMN origin TEXT;
CREATE INDEX IF NOT EXISTS oplog_origin ON oplog(origin);

-- conflict 대장(복제 대상, R7.4): 돌아온 노드가 올린, 새 Active 에 없는 꼬리 항목. state: pending · reapplied · discarded.
CREATE TABLE IF NOT EXISTS repl_conflicts(
  id TEXT PRIMARY KEY,
  origin_node TEXT NOT NULL,
  epoch INTEGER NOT NULL,
  seq INTEGER NOT NULL,
  "table" TEXT NOT NULL,
  op TEXT NOT NULL,
  pk TEXT,
  json TEXT,
  detected_us INTEGER NOT NULL,
  state TEXT NOT NULL DEFAULT 'pending',
  resolved_by TEXT,
  resolved_us INTEGER,
  note TEXT,
  UNIQUE(origin_node, epoch, seq));
