# PLAN — S17 E-map (factory f-20261025-175157-cdd2 · 카드 c8)

## 목표
설계 문서 S17(docs/designs/2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md 의 "S17 E-map") 과 wireframes/EMap.dc.html 대로
`apps/nvr-client/src/screens/emap` 에 E-map(objectName `S17`)을 만든다: 지도 · 평면도 목록, 계층(지역별 지도 · 하위 지도 링크),
카메라 아이콘(상태색 토큰 · 방향 · 시야각), 알람 강조, 아이콘 클릭 = 미리보기 + `live.focusCamera` · `playback.open`,
편집(배경 이미지 · 카메라 MIME 끌어 놓기 · 저장 실패 · 권한 없음 = 비활성 + 툴팁), 의도 `emap.open {map_id?, camera?}`,
서버 지도 API 는 PRD 대로 · 없으면 그 상태. 시험 tests/screens_emap(offscreen 그리기 · 편집 · 저장, 가짜 서버), E2E s17-*.json.

## 바꾼 파일(이 카드 경로만)
- `apps/nvr-client/src/screens/emap/emap_logic.{h,cpp}` — 순수 계산: 카메라 위치(map_id · map_x · map_y) · 지도 API 해석(Plan: 이미지 유무 · 부채꼴 · 핫스팟) ·
  StatusBook(이벤트 · 끊김 · 알람, 우선순위 알람 > 끊김 > 이벤트 > 정상, 이벤트 10분 유지) · 계층 요약(카메라 n · 이벤트 n) ·
  `camerasOf` · `siblingMaps`(층 단추) · `autoHotspots`(캠퍼스 보기) · `Draft` · `saveOps`(평면도 → 카메라 위치 → 부채꼴) · `planType` · `megabytes`.
  지역 색인 · Op 는 `screens/region_group/region_group_logic.h`, 이벤트 행 해석은 `screens/live/event_panel.h` 의 것을 그대로 쓴다.
- `emap_canvas.{h,cpp}` — 평면도 판 `S17-01`: 평면도(없으면 빈 판) · 핫스팟(점선, 카메라 n · 이벤트 n) · 부채꼴 · 원(상태 고리 토큰 ok/ev/rec, 기호 ! ✕ ◆) ·
  이름표 · 선택 고리 · 깜박임(500ms, 끔 · 동작 줄이기면 고리 고정) · 휠 확대. 보기: 클릭 = cameraClicked, 끌기 = 카메라 MIME. 편집: 원 끌어 옮기기 ·
  카메라 MIME 놓기. 시험 · E2E 용 동적 속성 cameraStates · blinking · zoom · hasPlanImage · hotspotCount · editing · selectedCamera.
- `emap_page.{h,cpp}` — 화면 `S17`: 도구줄(경로 S17-01-path · [상위 지역] S17-01-up · 층 S17-01-floor-<id> · 칩 S17-01-plan · [시야각] S17-01-cones ·
  [이벤트 깜박임] S17-01-blink · [편집] S17-05-edit · 저장 칩 S17-05-status(saveState readonly|switching|saving|failed|dirty|saved)) ·
  저장 실패 띠 S17-failed(S17-failed-text · S17-retry · S17-discard) · 상태 틀 S17-state · 범례 S17-legend · 확대 S17-01-zoom-in/out/fit ·
  미리보기 S17-04(S17-04-name · -status · -video · -stream · -live · -playback · -close) · 하위 지도 S17-03-list · 카메라 목록 S17-02-list(행 자리표 S17-02-list-row-<n>) ·
  편집 칸 S17-05(S17-05-image · -image-error · -target · -dir · -fov · -range · -cancel · -save).
- `install.cpp` — 도구 창 "emap"(제목 E-map) + 의도 `emap.open {map_id?, camera?}`.
- `apps/nvr-client/tests/screens_emap/emap_logic_test.cpp`, `emap_page_test.cpp` — 아래 "검증".
- `apps/nvr-client/e2e/scenarios/s17-emap.json` — S11 로 지역 · 카메라 → E-map 빈 상태 → 편집 · 끌어 놓기 · 저장 → 미리보기 → 캔버스 S17 비교 → 정리.

## 서버 계약
- 지도 목록 · 계층: `GET /api/v1/regions`. 카메라: `GET /api/v1/cameras`(map_id · map_x · map_y, conn_state 가 있으면 처음 상태).
- 위치 저장: `PUT /api/v1/cameras/{id} {map_id, map_x, map_y}`(camera.manage, 실서버에 있음 — 부분 병합).
- 상태: `GET /api/v1/events?from=<now-10분>&limit=500`, `GET /api/v1/alarms?state=open`(2단계, 없으면 무시), SSE event · camera_state · alarm · config_changed.
- 지도 API(PRD 에 없음 — DECISIONS 2): `GET /api/v1/maps` · `GET /api/v1/maps/{id}/image` · `PUT /api/v1/maps/{id}` · `PUT /api/v1/maps/{id}/image`.
  없으면 칩 "평면도 · 시야각 서버 준비 중", [시야각] · [평면도 바꾸기] · 방향 칸 비활성 + 툴팁. 실서버(지금)는 이 상태다.

## 진행
- [x] 설계 · 와이어프레임 · PRD · 기존 화면(S11 · S18 · S22) 관례 조사
- [x] emap_logic · emap_canvas · emap_page · install
- [x] 시험 tests/screens_emap(논리 6 · 화면 11 · 설치 1)
- [x] E2E s17-emap.json
- [x] 빌드 · 시험 통과 확인(아래 검증 칸에 명령 · 결과)
- [x] check.ps1 과 같은 전체 빌드 + ctest(-LE perf) — 다른 빌드 트리에서(아래 이유)
- [ ] 헤디드 E2E s17-emap.json 실행 — 이 세션에서는 돌리지 않았다(아래)

## 화면 상태
- 불러오는 중: 처음 "지도 불러오는 중…", 평면도 이미지를 받는 동안 "○ 평면도 불러오는 중…".
- 빈 상태: 지역 없음 → "지역이 없습니다" + [지역 · 그룹 열기](settings.open region_group). 평면도 · 놓인 카메라 · 하위 지역 없음 → "평면도 없음 · <지역>" +
  "카메라 n대 · 목록에서 보기" + [평면도 올리기](지도 API 없으면 [카메라 배치하기]) — 권한이 없으면 버튼 대신 안내.
- 오류: 지역 · 카메라 실패 → "서버 응답 없음 · 시도 n회" + 다시 시도(직전 내용 흐리게). 평면도 이미지 실패 → "평면도를 불러오지 못했습니다 · 지역 · 원인 · 시도 n회".
- 권한 없음: 403 → 권한 없음 카드(LIVE). 편집 권한(camera.manage) 없음 → [편집] 비활성 + 툴팁 "권한: camera.manage 필요", 칩 "보기 전용".
- 서버 전환 중: SessionManager Reconnecting → [편집] · [저장] 잠김 + 툴팁, 칩 "⟳ 서버 전환 중 · 변경 잠김". sessionRestored 뒤 남은 저장을 다시 보낸다.
- 저장 실패: 띠 + 원인 · 시각 · 남은 요청 n건, 편집 내용 유지, [다시 시도](남은 것부터) · [변경 버리기](서버 값으로).

## 검증(명령 · 결과)
- 빌드 트리: `scripts/check.ps1` 의 build/check 는 vcpkg 설치 잠금(`nvr-deps/vcpkg/buildtrees/vcpkg-running.lock`)을 다른 작업 십여 개가
  줄 서 기다려 40분 넘게 못 들어갔다. 그래서 `$TEMP\b` 에 같은 생성기(VS 18 2026 x64, Release)로 구성하고 이미 설치된 의존성을 읽기 전용으로 썼다:
  `cmake -S . -B $TEMP\b -G "Visual Studio 18 2026" -A x64 -DNVR_DEPS=C:/workspace_cpp/nvr-deps -DVCPKG_MANIFEST_INSTALL=OFF
  -DVCPKG_INSTALLED_DIR=C:/workspace_cpp/open-nvr-dev/build/check/vcpkg_installed`. 실행은 check.ps1 처럼 PATH 에 ffmpeg\bin · Qt\6.8.3\msvc2022_64\bin, `QT_QPA_PLATFORM=offscreen`.
- `nvr_client_screens_emap_test.exe` → `[  PASSED  ] 18 tests.`(논리 6 · 화면 11 · 설치 1). E-map 파일 경고 없음.
- 부하 흔들림: 같은 실행 파일 4개를 동시에 `--gtest_repeat=10` → 처음엔 HierarchyNavigation 에서 접근 위반(아래 "발견"),
  고친 뒤 두 번 돌려 모두 `passed=10 failed=0` × 4.
- 공용 시험: `nvr_client_ui_test`(hex 금지 검사 `ThemeTokens.NoHexColorsOutsideTokenTable` 포함) 18 · `nvr_client_app_test` 3 ·
  `nvr_client_screens_host_test` 5 · `nvr_client_actions_test` 17 모두 통과. `Select-String '#[0-9a-fA-F]{3,8}' src/screens/emap/*` → 0건.
- 전체: `cmake --build $TEMP\b --config Release` 성공 → `ctest --test-dir $TEMP\b -C Release --output-on-failure --timeout 300 -LE perf`
  → `99% tests passed, 1 tests failed out of 995` — 실패는 `RtspClientUdp.StreamsOverUdp`(서버 RTSP UDP, 이 카드와 무관). 혼자 다시 돌리면
  `--repeat until-fail:3` 로 3/3 통과 → 부하 때 흔들리는 기존 시험.
- 눈으로 비교: `NVR_TEST_GRAB_DIR=$TEMP` 로 화면 시험을 돌리면 `emap-f1.png` 를 남긴다(offscreen 이라 한글 글꼴은 네모). 도구줄 · 층 단추 ·
  평면도 · 부채꼴 · 상태 고리 · 핫스팟 · 범례 · 확대 · 미리보기 · 오른쪽 목록 배치가 EMap.dc.html 과 같은 자리. 이것으로 고친 것: 부채꼴이 평면도 밖으로
  나가던 것(clip), 하위 지도 칸이 행보다 크던 것, 층 단추가 보이지 않던 것(매번 다시 만들던 것을 목록이 바뀔 때만으로 + show).
- 헤디드 E2E(`scripts/e2e.ps1 -Scenario apps/nvr-client/e2e/scenarios/s17-emap.json`)는 돌리지 않았다: build/e2e 구성이 같은 vcpkg 잠금 줄에
  서야 하고, 실제 마우스를 움직여 함께 도는 다른 작업자의 E2E 와 겹친다. 시나리오의 objectName · 의도 · 순서는 화면 시험이 같은 이름으로 확인한다.

## 발견
- 핫스팟 클릭 신호가 `spots_` 안 문자열을 참조로 넘기고, `openMap` 이 그 참조를 `map_` 에 넣기 전에 `refreshAll` 로 spots_ 를 다시 채워
  끊어진 참조가 됐다(부하에서만 접근 위반 · 쓰레기 지도 id). 캔버스는 복사해 보내고, `openMap · focusCamera · selectCamera` 는 값으로 받는다.
- 목록 행 클릭에서 미리보기 · 지도 이동이 목록을 다시 채우므로 클릭을 보내는 중인 행이 지워질 수 있어 큐로 미룬다.

## 남은 일 · 알려진 한계
- "창" 메뉴 항목 없음(DECISIONS 3) — tests/app 의 하위 메뉴 수 단언 때문. 의도 `emap.open` 으로 연다.
- 하위 지역 그리기 · 부채꼴 끝 끌기 없음(DECISIONS 5). 방향 · 시야각 · 거리는 숫자 칸.
- 지도 API 는 서버가 만들어야 한다(DECISIONS 2 의 계약).
- 헤디드 E2E(scripts/e2e.ps1)는 실제 마우스를 움직이므로 check.ps1 에 없다.
