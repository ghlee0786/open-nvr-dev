-- 사용자 로그인 상태(S12 사용자 목록 — 마지막 로그인 · 마지막 실패 · 잠긴 시각). 노드 로컬(복제 목록 kReplicated 밖) —
-- user_lockout 과 같다. 세션 행은 세션이 끝나면 지워지므로 마지막 로그인은 여기에 둔다.
CREATE TABLE IF NOT EXISTS user_login(
  user_id TEXT PRIMARY KEY,
  last_login_us INTEGER,
  last_login_ip TEXT,
  last_failed_us INTEGER,
  last_failed_ip TEXT);
ALTER TABLE user_lockout ADD COLUMN locked_at_us INTEGER;
