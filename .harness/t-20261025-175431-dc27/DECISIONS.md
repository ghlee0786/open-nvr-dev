# 결정 기록 — S17 E-map (c8)

## 1. 지도 = 지역 노드, 카메라 위치 = PRD 카메라 열(map_id · map_x · map_y)
- options: (a) 지역과 따로인 "지도" 목록을 서버에 새로 둔다 (b) 지역 노드마다 지도 하나(map_id = 지역 id), 위치는 PRD 의 `cameras.map_id · map_x · map_y` 를 `PUT /api/v1/cameras/{id}` 로
- chosen: (b)
- why: 설계 S17-01 이 "지역 노드별 평면도", 시나리오 13번이 "지역 트리와 같은 계층에 평면도" 라고 정해 두었고, PRD 카메라 표에 이미 map_id · map_x · map_y 가 있으며 실서버 `PUT /cameras/{id}` 가 부분 병합으로 저장한다(routes_cameras.cpp `merged`). pattern: follow-recommended · reuse.
- effect: map_x · map_y 는 평면도 왼쪽 위 기준 0~1. 지도 목록 · 계층은 `GET /api/v1/regions`(지역 · 그룹 S11 의 RegionIndex 를 그대로 씀). 지역과 다른 지도 id 를 쓰게 되면 `emap_logic.cpp` 의 `camerasOf` · `saveOps` 의 map_id 와 `EmapPage::finishLoad` 의 지도 고르기만 바꾼다.

## 2. PRD 에 없는 지도 API — 화면이 기다리는 계약을 정하고, 없으면 그 부분만 "서버 준비 중"
- options: (a) 평면도 · 방향 · 시야각을 그리지 않는다 (b) 클라이언트가 임의 값(기본 방향)으로 그린다 (c) 필요한 엔드포인트를 정해 불러 보고, 404 · 405 · 501 이면 그 부분만 서버 준비 중
- chosen: (c). 계약(서버 쪽에서 만들 것):
  - `GET /api/v1/maps` → `[{id(=지역 id), image:{content_type, bytes}|null, version?, cameras:[{camera, dir_deg(0=오른쪽, 시계 방향), fov_deg, range(평면도 긴 변 비율 0~1)}], hotspots:[{region_id, x, y, w, h}(0~1)]}]` (또는 `{items:[…]}`)
  - `GET /api/v1/maps/{id}/image` → `{content_type: image/png | image/svg+xml, data_base64}`
  - `PUT /api/v1/maps/{id}` `{cameras:[…], hotspots:[…]}` → 지도 행(camera.manage)
  - `PUT /api/v1/maps/{id}/image` `{content_type, data_base64}` → 지도 행(camera.manage, 원본 20 MB 넘으면 413)
- why: 목표가 "서버 지도 API 는 PRD 계약대로 쓰고, 없으면 그 상태를 보인다" 이고 화면 공통 규칙이 가짜 데이터를 금한다. RestClient 는 JSON 본문만 다루므로(net/** 는 못 고친다) 이미지는 base64 JSON 으로 정했다. pattern: follow-recommended.
- effect: 실서버에서는 도구줄 칩 `S17-01-plan` "평면도 · 시야각 서버 준비 중"(툴팁에 엔드포인트) · [시야각] 비활성 · 편집의 [평면도 바꾸기] · 방향 · 시야각 · 거리 칸 비활성 + 툴팁. 카메라 배치(위치)는 PRD 열이라 그대로 된다. 서버가 위 API 를 만들면 클라이언트는 바꿀 것이 없다. 모양을 바꾸려면 `emap_logic.cpp` 의 `plansFromJson` · `saveOps` 와 `EmapPage::loadImage` 만 고친다.

## 3. "창 › E-map" 메뉴 항목 없이 도구 창 + 의도로만 연다
- options: (a) `host->addToolWindow`(창 하위 메뉴가 생김) (b) `window->addToolWindow` 로 창만 등록, 의도 `emap.open` 으로 연다
- chosen: (b)
- why: `tests/app/app_test.cpp` 의 `ScreensInstalledAfterLoginBuildMenu` 가 주 메뉴의 하위 메뉴 수를 2개로 고정해 두어 "창" 하위 메뉴를 만들면 기존 시험이 깨진다. 시스템 상태(S18) · 카메라 검색 · 재생 · 이벤트 검색이 같은 이유로 같은 방식을 쓴다(health/install.cpp 의 주석). pattern: reuse.
- effect: 메뉴에서는 아직 E-map 을 못 연다(명령 팔레트 · 다른 화면의 의도 `emap.open` 으로 연다). 그 단언이 풀리면 install.cpp 의 `window->addToolWindow` 한 줄을 `host->addToolWindow` 로 바꾸면 "창 › E-map" 이 생긴다 — 바꿀 곳: apps/nvr-client/tests/app/app_test.cpp(하위 메뉴 수 단언), 이 카드 경로 밖이라 고치지 않았다.

## 4. 카메라 상태의 출처와 우선순위
- options: (a) 서버 카메라 행에 상태를 기다린다 (b) 이벤트 · 알람 · SSE 로 화면이 모은다
- chosen: (b) 미확인 이벤트(최근 10분, `GET /api/v1/events?from=` + SSE `event`) = "이벤트", 알람(열린 `GET /api/v1/alarms?state=open` — 2단계라 없으면 무시 + SSE `alarm` + 알람에 연결된 이벤트 `data.alarm_id`) = "알람", SSE `camera_state`(online 아님) · 카메라 행의 `conn_state`(있으면) = "끊김". 우선순위 알람 > 끊김 > 이벤트 > 정상.
- why: PRD `GET /cameras` 는 연결 상태를 약속하지 않고, 설계 S17-02 는 "● 정상 · ! 이벤트 · ✕ 끊김 + 이벤트면 깜박임", 목표는 "알람 중인 카메라 강조". 이벤트 행 해석은 라이브 이벤트 패널의 `liveEventFromJson` 을 그대로 쓴다. pattern: reuse · follow-recommended.
- effect: 이벤트 유지 시간은 `emap_logic.h` 의 `kEventHoldUs`(10분). 알람은 빨강 고리 3px + ◆(diamond-fill) + 깜박임, 끊김은 빨강 고리 + ✕(x-circle-fill), 부채꼴은 끊김이면 그리지 않는다.

## 5. 하위 지역 핫스팟 그리기 · 원 끝을 끌어 방향 바꾸기는 하지 않는다
- options: (a) 설계 S17-05 의 [하위 지역 그리기] · 부채꼴 끝 끌기까지 만든다 (b) 목표가 정한 편집(배경 이미지 올리기 · 카메라 끌어 놓기 · 저장 실패 · 권한)만 하고 방향 · 시야각 · 거리는 숫자 칸으로
- chosen: (b)
- why: 목표 범위 밖 기능을 지어내지 않는다(작업 규칙). 핫스팟은 서버 값을 그리고, 서버 핫스팟 · 평면도가 없으면 하위 지역을 상자로 자동 배치(캔버스의 캠퍼스 보기)하며, 하위 지도는 오른쪽 목록(S17-03-list)과 층 단추로도 연다. pattern: follow-recommended.
- effect: 편집 도움말에 "하위 지역 그리기는 서버 준비 중" 으로 적었다. 더하려면 `EmapCanvas` 에 사각형 그리기 모드와 `Draft` 에 hotspots 를 더하고 `saveOps` 의 PUT /maps 본문에 넣는다.

## 6. 동작 줄이기 감지
- options: (a) 앱 설정 항목을 새로 만든다 (b) 시스템 설정(Windows `SPI_GETCLIENTAREAANIMATION`)을 읽는다
- chosen: (b) `emap::systemReducedMotion()`, Deps 로 바꿀 수 있게(시험은 고정값)
- why: 설계 "시스템 동작 줄이기 설정이면 깜박이지 않음" 그대로이고, 저장소에 공용 감지 함수가 없으며 ui/** 는 이 카드가 못 고친다. pattern: follow-recommended.
- effect: 다른 화면도 쓰게 되면 ui/ 로 옮기면 된다. 깜박이지 않을 때도 고리는 늘 보인다(색만으로 구분하지 않게 ! ✕ ◆ 기호도 함께).

## 7. E2E 는 S11 화면으로 지역을 만들고 끝나면 지운다 — 카메라의 map_id 는 남는다
- options: (a) 데모 데이터에 지역이 없으므로 빈 상태만 본다 (b) S11 으로 지역 · 카메라를 넣고 E-map 에서 배치 · 저장한 뒤 지역을 지운다
- chosen: (b) `e2e/scenarios/s17-emap.json`
- why: 실서버 계약(PUT /cameras/{id} map_id · map_x · map_y)을 실제로 지나가게 하고 캔버스 S17 과 비교할 그림을 얻는다. s11-region-group.json 과 같은 순서 · 이름을 쓴다. pattern: broad · verify.
- effect: 지역을 지워도 그 카메라 행의 map_id · map_x · map_y 는 남는다(지워진 지역 id 를 가리켜 어느 지도에도 보이지 않는다 — 화면 동작에는 영향 없음). 지도에서 빼기 동작이 생기면 마지막에 그것으로 되돌린다.
