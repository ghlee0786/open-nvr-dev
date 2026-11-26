-- 노드 로컬(복제하지 않음, PRD R7.4 · U-019 H2 C3): 카메라마다 노드가 따로 재는 값. cameras 의 같은 열에도 적고 여기에
-- 미러해 스냅숏을 받은 뒤 내 값으로 되돌린다. 번호 0514 — 0512(ui2 6f4b) · 0513(ui2 b1f6) 다음(스키마 판 규칙).
CREATE TABLE IF NOT EXISTS camera_runtime(
  camera_id TEXT PRIMARY KEY,
  time_offset_ms INTEGER,
  probe_state TEXT,
  probed_us INTEGER,
  updated_us INTEGER);
INSERT OR IGNORE INTO camera_runtime(camera_id, time_offset_ms, probe_state, probed_us, updated_us)
  SELECT id, time_offset_ms, probe_state, probed_us, updated_us FROM cameras;
