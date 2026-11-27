-- 북마크 · 잠금 의도(PRD R7.5 「북마크 · 잠금 의도 · 대장은 nvr.db(복제 대상)」, S21). 잠금 동작은 2단계(U7)지만 스키마는 1단계.
-- recindex.db 의 옛 bookmarks 표는 쓰는 코드가 없었다(옮길 행 없음). 번호 0517: 원장 0511~0516 다음.
CREATE TABLE bookmarks(
  id TEXT PRIMARY KEY,
  camera_id TEXT NOT NULL,
  start_us INTEGER NOT NULL,
  end_us INTEGER NOT NULL,
  title TEXT,
  note TEXT,
  created_by TEXT,
  created_us INTEGER,
  locked INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX bookmarks_cam_time ON bookmarks(camera_id, start_us);
CREATE TABLE retention_holds(
  id TEXT PRIMARY KEY,
  camera_id TEXT NOT NULL,
  from_us INTEGER NOT NULL,
  to_us INTEGER NOT NULL,
  reason TEXT,
  source TEXT NOT NULL,            -- bookmark · subject_request · legal
  created_by TEXT,
  created_us INTEGER,
  released_by TEXT,
  released_us INTEGER
);
CREATE TABLE hold_status(
  hold_id TEXT NOT NULL,
  node_id TEXT NOT NULL,
  applied_us INTEGER,
  files INTEGER,
  PRIMARY KEY(hold_id, node_id)
);
