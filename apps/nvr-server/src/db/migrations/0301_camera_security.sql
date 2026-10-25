-- 카메라 보안 공용 필드(PRD R5.3): 녹음 · 청취 기본 잠금(R8.10) · RTSP Basic 허용 · 장치 지문 상태(R15) · 세션 한도(R20.2).
-- 옛 recording.record_audio 는 JSON 안의 값이라 SQL 로 옮기지 않는다 — 서버가 시작할 때 ingest::retireRecordAudio 가
-- 지우고, true 였던 카메라는 감사(audio.policy)를 남긴다(감사 로그는 audit.db 라 마이그레이션이 쓰지 못한다).
ALTER TABLE cameras ADD COLUMN site_type TEXT DEFAULT 'public';         -- public | non_public
ALTER TABLE cameras ADD COLUMN audio_policy TEXT DEFAULT 'disabled';    -- disabled | live_only | live_and_record
ALTER TABLE cameras ADD COLUMN audio_basis TEXT;                        -- JSON: {ground, doc_ref, reason}
ALTER TABLE cameras ADD COLUMN max_sessions INTEGER;                    -- 관리자 값. NULL 이면 실측 → 3
ALTER TABLE cameras ADD COLUMN allow_basic_auth INTEGER DEFAULT 0;      -- RTSP Basic 허용(기본 끔)
ALTER TABLE cameras ADD COLUMN identity_state TEXT DEFAULT 'ok';        -- ok | mismatch
