-- 내보내기 작업(PRD R16 · R8.9 반출 대장). 노드 로컬 표다 — 작업 · 만든 파일은 그 노드의 <data>/exports/<id>/ 에 있으므로
-- 복제하지 않는다. 행은 정리(24시간 뒤 expired) 뒤에도 대장으로 남기고, 파일만 지운다.
CREATE TABLE exports(
  id TEXT PRIMARY KEY,
  kind TEXT NOT NULL,                -- export · subject_request
  origin TEXT NOT NULL,              -- playback · download · api
  state TEXT NOT NULL,               -- queued · preparing · ready · partial · failed · cancelled · expired
  progress REAL NOT NULL DEFAULT 0,  -- 0~1
  created_by TEXT NOT NULL,          -- user_id
  created_by_name TEXT,
  created_us INTEGER NOT NULL,
  finished_us INTEGER,
  expires_us INTEGER NOT NULL,
  reason TEXT NOT NULL,
  purpose TEXT,
  request TEXT NOT NULL,             -- 받은 본문(JSON, password 는 넣지 않는다)
  excluded TEXT NOT NULL DEFAULT '[]',  -- [{camera, ranges:[[s,e]], why}]
  files TEXT NOT NULL DEFAULT '[]',     -- [{n, name, camera, from_us, to_us, bytes, sha256, ready}]
  error TEXT);
CREATE INDEX exports_user ON exports(created_by, created_us);
CREATE INDEX exports_state ON exports(state);
