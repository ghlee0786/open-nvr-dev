-- PTZ 제한 · 프라이버시 마스크(PRD R15 · S22 P1). JSON 글자, NULL = 없음. 번호 0518 — 0515(529c) · 0516(0bff) ·
-- 0517(f304) 다음(스키마 판 규칙).
ALTER TABLE cameras ADD COLUMN ptz_limits TEXT;
ALTER TABLE cameras ADD COLUMN privacy_masks TEXT;
