-- 카메라 구간 TLS 신뢰 규칙(V10 — RTSPS · HTTPS ONVIF): pinned | ca | tofu. tofu 는 첫 연결의 인증서 지문을 서버가
-- tls_fingerprint 에 저장하고, 그 뒤로 바뀌면 연결을 거부한다(identity_state=mismatch · 감사 camera.identity_mismatch).
ALTER TABLE cameras ADD COLUMN tls_trust TEXT DEFAULT 'tofu';
ALTER TABLE cameras ADD COLUMN tls_fingerprint TEXT;  -- 소문자 hex SHA-256(인증서 DER)
ALTER TABLE cameras ADD COLUMN tls_ca_pem TEXT;       -- ca 의 신뢰 CA(비면 OS 기본 저장소)
