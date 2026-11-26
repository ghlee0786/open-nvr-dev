-- E-map 지도 메타데이터(PRD R12.2 · 설계 S17). 지도 id = 지역 id. 복제 대상(kReplicated)이다.
-- 평면도 이미지는 여기 두지 않는다(다음 장 — 크기 상한 · 복제 방식 결정 뒤).
CREATE TABLE maps(
  id TEXT PRIMARY KEY,                  -- regions.id
  cameras TEXT NOT NULL DEFAULT '[]',   -- [{camera, dir_deg, fov_deg, range}] — 부채꼴(방향 · 시야각 · 거리)
  hotspots TEXT NOT NULL DEFAULT '[]',  -- [{region_id, x, y, w, h}] — 하위 지역 영역, 평면도 왼쪽 위 기준 0~1
  updated_us INTEGER NOT NULL
);
