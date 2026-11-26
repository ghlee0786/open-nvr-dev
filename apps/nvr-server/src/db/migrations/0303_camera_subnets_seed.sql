-- 카메라 검색 범위(settings.camera_subnets, R15)가 생기기 전 판에서 올라온 설치 — 대역이 비어 있으면 수동 등록 · 주소 변경 ·
-- 조사가 모두 막힌다(Q35). 이미 등록된 카메라가 있으면 표시만 남기고, 서버가 시동 때 그 호스트(/32 · /128)로 한 번 채운다
-- (onvif::seedCameraSubnets — 감사 camera_subnets.change · 로그, 결정 P(2)). 새 설치(카메라 없음)는 표시가 없어 빈 목록으로 시작한다.
CREATE TABLE upgrade_tasks(name TEXT PRIMARY KEY);
INSERT INTO upgrade_tasks(name)
  SELECT 'camera_subnets_seed' WHERE EXISTS(SELECT 1 FROM cameras)
    AND NOT EXISTS(SELECT 1 FROM settings WHERE key = 'camera_subnets');
