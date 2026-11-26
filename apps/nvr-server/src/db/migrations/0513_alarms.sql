-- 알람(R12.5 · 2단계 표 「알람」, S16). 노드 로컬 — 알람을 만드는 이벤트(events.db)가 노드 로컬이다. 규칙 계약(S19) 전까지는
-- 기본 규칙(severity ≥ 2 이벤트, 같은 카메라 · 유형 60초 묶음)만 만들고 rule_id 는 비운다.
-- 번호 0513: 스키마 판 = 마이그레이션 최대 번호(0512 다음).
CREATE TABLE alarms(
  id TEXT PRIMARY KEY,
  event_id TEXT NOT NULL,          -- 묶음의 첫 이벤트
  rule_id TEXT,
  camera_id TEXT NOT NULL,
  type TEXT NOT NULL,
  severity INTEGER NOT NULL,
  state TEXT NOT NULL,             -- open · claimed · resolved · false_alarm · escalated
  owner TEXT,
  memo TEXT,
  sop_json TEXT,
  count INTEGER NOT NULL DEFAULT 1,
  opened_us INTEGER NOT NULL,
  last_us INTEGER NOT NULL,        -- 묶음의 마지막 이벤트 시각
  closed_us INTEGER
);
CREATE INDEX alarms_opened ON alarms(opened_us);
CREATE INDEX alarms_group ON alarms(camera_id, type, opened_us);
