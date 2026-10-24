-- 인증 · 세션 정책. 세션 표를 최종 모양으로 바꾸고(복제 대상 sessions · 노드 로컬 session_activity), 비밀번호 이력 ·
-- 관리 단말 목록 · 직무 분리된 기본 프로파일을 넣는다.

-- 세션은 다시 로그인하면 되므로 옛 행을 옮기지 않는다(키가 token_hash 에서 session_id 로 바뀐다).
DROP INDEX IF EXISTS sessions_user;
DROP TABLE sessions;
CREATE TABLE sessions(
  session_id TEXT PRIMARY KEY,
  token_hash TEXT UNIQUE NOT NULL,
  resume_hash TEXT,
  user_id TEXT NOT NULL,
  kind TEXT NOT NULL,                -- mgmt(관리 권한을 하나라도 가진 세션) · work
  created_us INTEGER NOT NULL,
  absolute_until_us INTEGER NOT NULL,
  epoch_issued INTEGER,
  origin_node TEXT,
  ip TEXT,
  locked_us INTEGER,
  revoked_us INTEGER,
  revoke_reason TEXT);
CREATE INDEX sessions_user ON sessions(user_id);
-- 노드 로컬(복제하지 않는다) — 요청마다 바뀌는 값
CREATE TABLE session_activity(
  session_id TEXT PRIMARY KEY,
  state TEXT NOT NULL,               -- active · locked
  last_activity_us INTEGER NOT NULL, -- 사람 입력(활동 신호 · 사용자 행위 요청)만 갱신한다
  last_seen_us INTEGER NOT NULL,     -- 모든 요청
  perm_epoch_seen INTEGER);

-- 최근에 쓴 비밀번호 해시(지금 것 포함, 사용자마다 최근 3개만 남긴다)
CREATE TABLE password_history(user_id TEXT NOT NULL, hash TEXT NOT NULL, created_us INTEGER NOT NULL);
CREATE INDEX password_history_user ON password_history(user_id, created_us);

-- 서버 PC 자신(루프백)만 관리 단말로 둔다. 설치 때 첫 관리 단말 IP 를 더한다.
INSERT OR IGNORE INTO settings(key, value) VALUES('mgmt_terminals',
  '[{"ip":"127.0.0.1","label":"서버 PC","kind":"admin"},{"ip":"::1","label":"서버 PC","kind":"admin"}]');

-- 이미 설치된 DB 의 기본 프로파일을 직무 분리에 맞춘다. 감사 로그는 nvr.db 밖(audit.db)이라 여기서 쓰지 못하므로
-- 바꿨다는 표시를 남기고 서버가 시작할 때 감사에 옮긴다. 새 DB 는 시드보다 먼저 여기서 넣는다.
INSERT INTO cluster_state(key, value)
  SELECT 'pending_audit.builtin_roles', '["role-sysadmin","role-secadmin"]'
  WHERE EXISTS(SELECT 1 FROM roles WHERE id IN ('role-sysadmin', 'role-secadmin'));
INSERT OR REPLACE INTO roles(id, name, builtin, profile) VALUES('role-sysadmin', '시스템관리자', 1,
  '{"id":"role-sysadmin","name":"시스템관리자","builtin":true,"global":["system.config","user.manage","role.manage","camera.manage","camera.discover","region.manage","group.manage","storage.manage","event.rule.manage","cluster.manage","layout.publish","export.approve","request.manage"],"camera_rules":[{"scope":"all","target":"","allow":1023,"deny":0}],"playback_limit_hours":0,"ptz_priority":50,"session_limit":0,"allowed_ips":[]}');
INSERT OR REPLACE INTO roles(id, name, builtin, profile) VALUES('role-secadmin', '보안관리자', 1,
  '{"id":"role-secadmin","name":"보안관리자","builtin":true,"global":["user.manage","role.manage"],"camera_rules":[],"playback_limit_hours":0,"ptz_priority":50,"session_limit":0,"allowed_ips":[]}');
