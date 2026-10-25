-- 기본 스키마. 번호 표(schema_migrations)가 생기기 전 판은 PRAGMA user_version 에 적용 개수를 두었다 —
-- 같은 값을 남겨 user_version ≥ 1 이면 이 파일이 적용됐다고 보는 규칙과 맞춘다.
CREATE TABLE cameras (
  id TEXT PRIMARY KEY,
  name TEXT NOT NULL, description TEXT, enabled INTEGER DEFAULT 1,
  region_id TEXT REFERENCES regions(id),
  host TEXT NOT NULL, http_port INTEGER DEFAULT 80, onvif_url TEXT,
  username TEXT, password_enc BLOB,
  vendor TEXT, model TEXT, firmware TEXT, serial TEXT, hardware_id TEXT, mac TEXT, endpoint_ref TEXT,
  onvif_profiles TEXT,
  services TEXT,
  capabilities TEXT,
  media_profiles TEXT,
  record_profile TEXT, live_profile TEXT,
  recording TEXT,
  rtsp_transport TEXT DEFAULT 'tcp',
  rtsp_cache TEXT,
  time_offset_ms INTEGER DEFAULT 0,
  probe_state TEXT, probed_us INTEGER,
  geo_lat REAL, geo_lng REAL, map_id TEXT, map_x REAL, map_y REAL,
  created_us INTEGER, updated_us INTEGER
);
CREATE TABLE regions(id TEXT PRIMARY KEY, parent_id TEXT, name TEXT NOT NULL, sort INTEGER DEFAULT 0);
CREATE TABLE "groups"(id TEXT PRIMARY KEY, name TEXT NOT NULL, sort INTEGER DEFAULT 0);
CREATE TABLE group_members(group_id TEXT, camera_id TEXT, sort INTEGER DEFAULT 0, PRIMARY KEY(group_id, camera_id));
CREATE TABLE users(id TEXT PRIMARY KEY, username TEXT UNIQUE NOT NULL, display_name TEXT, password_hash TEXT,
  must_change_password INTEGER DEFAULT 0, enabled INTEGER DEFAULT 1, password_changed_us INTEGER,
  created_us INTEGER, updated_us INTEGER);
CREATE TABLE roles(id TEXT PRIMARY KEY, name TEXT, builtin INTEGER DEFAULT 0, profile TEXT);
CREATE TABLE user_roles(user_id TEXT, role_id TEXT, PRIMARY KEY(user_id, role_id));
CREATE TABLE layouts(user_id TEXT PRIMARY KEY, version INTEGER, json TEXT, updated_us INTEGER);
CREATE TABLE event_targets(id TEXT PRIMARY KEY, kind TEXT, config TEXT);
CREATE TABLE settings(key TEXT PRIMARY KEY, value TEXT);
CREATE TABLE sessions(token_hash TEXT PRIMARY KEY, user_id TEXT, created_us INTEGER, last_seen_us INTEGER, ip TEXT);
CREATE TABLE user_lockout(user_id TEXT PRIMARY KEY, failed_count INTEGER, locked_until_us INTEGER);
CREATE TABLE audit(id INTEGER PRIMARY KEY AUTOINCREMENT, ts_us INTEGER, user_id TEXT, username TEXT, action TEXT,
  target TEXT, detail TEXT, ip TEXT, chain BLOB);
CREATE TABLE oplog(seq INTEGER PRIMARY KEY, epoch INTEGER, ts_us INTEGER, "table" TEXT, op TEXT, pk TEXT, json TEXT);
CREATE TABLE cluster_state(key TEXT PRIMARY KEY, value TEXT);
CREATE INDEX regions_parent ON regions(parent_id);
CREATE INDEX group_members_camera ON group_members(camera_id);
CREATE INDEX sessions_user ON sessions(user_id);
CREATE INDEX audit_ts ON audit(ts_us);
PRAGMA user_version=1;
