-- 이벤트 규칙(PRD R15 · R12.2 · 설계 S19). 복제 대상(kReplicated). 세 JSON 열의 모양은 PRD R12.2 `/event-rules` 줄
-- (클라이언트 ruleToJson 과 같다). 번호 0516 = 마이그레이션 순서 원장(0515 = maps 다음).
CREATE TABLE event_rules(
  id TEXT PRIMARY KEY,
  name TEXT NOT NULL,
  enabled INTEGER NOT NULL DEFAULT 1,
  priority INTEGER NOT NULL DEFAULT 2,      -- 3 심각 · 2 높음 · 1 보통(알람 심각도)
  triggers_json TEXT NOT NULL,
  conditions_json TEXT NOT NULL DEFAULT '{}',
  actions_json TEXT NOT NULL,
  sop_json TEXT,                            -- 대응 절차(S16-03) 체크리스트, 없으면 NULL
  updated_us INTEGER NOT NULL
);
