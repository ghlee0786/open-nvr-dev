-- S11: 지역 유형(site · building · floor · zone · room, 없으면 NULL) · 그룹 중첩 1단계(parent_id, 최상위면 NULL). PRD R8.3 · REST regions/groups.
ALTER TABLE regions ADD COLUMN type TEXT;
ALTER TABLE "groups" ADD COLUMN parent_id TEXT;
