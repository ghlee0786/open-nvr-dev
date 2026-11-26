-- S11: 지역 유형(site · building · floor · zone · room, 없으면 NULL) · 그룹 중첩 1단계(parent_id, 최상위면 NULL). PRD R8.3 · REST regions/groups.
-- 번호 0512: 스키마 판 = 마이그레이션 최대 번호라 복제 표(regions · groups)에 열을 더하는 이 파일은 지금 최대(0511)보다 커야 판이 오른다(옛 노드가 「없는 열」 로 복제를 멈추지 않게 — 판이 다르면 복제 전에 알림).
ALTER TABLE regions ADD COLUMN type TEXT;
ALTER TABLE "groups" ADD COLUMN parent_id TEXT;
