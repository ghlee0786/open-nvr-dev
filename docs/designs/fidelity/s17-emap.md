# S17 E-map — 대조 기록

## 1. 기준
- 보드: `EMap.dc.html`(S17 E-map(평면도)) · 캔버스 1440×900 · 배율 1(클라이언트 PNG 1440×900 @1x)
- canvas.json 메모 `n_s17`: S17-01 지역 트리 노드별 평면도 · S17-02 카메라 아이콘(방향 · 시야각 · 상태 · 이벤트 깜박임) ·
  S17-03 하위 지역 핫스팟 · S17-04 클릭 = 라이브 팝업 · 그리드로 끌기 · S17-05 편집 모드
- 문서: 설계 문서 `#### S17 E-map`(S17-01~05) · 공통 규칙(화면 상태 6종 · 권한 비활성 + 툴팁 · 위험 동작 = 10초 되돌리기) ·
  디자인 시스템(토큰 · 버튼 3종 · 상태 기호 + 글자 · 깜박임 1Hz 최대 10초 · 동작 줄이기)
- 서버: PRD 카메라 열 `map_id · map_x · map_y`(PUT /api/v1/cameras/{id}) · 지역 GET /api/v1/regions · 상태 GET /events · /alarms · SSE.
  평면도 · 부채꼴 · 핫스팟은 PRD 에 없는 지도 API(`GET /api/v1/maps` · `GET|PUT /api/v1/maps/{id}[/image]`) — 없으면 그 부분만 "서버 준비 중".
- 클라이언트: 브랜치 `cs/s17-emap` · 시험 `nvr_client_screens_emap_test`(offscreen) · 대조 PNG = `EmapFidelity.*`(NVR_TEST_GRAB_DIR)

## 2. 요소 대조표
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| (AppBar) | 상단 바 72 | 없음 | — | — | — | — | — | — | 남김 | E-map 은 "창" 의 도구 창 — 4절 |
| S17-head | 도구줄 제목 "E-map" + ? | 있음 | 같음 | 15 · 600 | 같음 | tb · tx | — | 있음(S17 E-map) | 같음 | |
| S17-01-path | 위치 경로 | 있음 | 같음 | 12.5 | 지역 계층 이름 › | tx3 | — | — | 같음 | 경로는 지역 트리 그대로(캔버스는 "본관동 1층" 을 한 노드로 씀) |
| S17-01-up | [상위 지역] | 있음 | 같음 | 고스트 작은 | 같음 | tx2 | — | — | 같음 | 최상위에서는 숨김(canUp) |
| S17-01-floors | 층 단추(seg) | 있음 | 같음 | seg 2px 안쪽 | 형제 지도 이름 | bg · ln2 · acb · act | 켬 = acb 바탕 | — | 고침 | 부모 + 형제. 최상위(캠퍼스 보기)는 최상위 지도 + 자기 하위 — 이전에는 캠퍼스에서 층 단추가 통째로 숨었다(시험 CampusBuildings · HierarchyNavigation) |
| S17-01-plan | 칩 "평면도 · 시야각 서버 준비 중" | 추가 | 층 단추 뒤 | 칩 | — | tx3 | — | 툴팁 = 엔드포인트 | 남김 | 지도 API 없을 때만 — 4절 |
| S17-01-cones | [시야각] 켬 · 끔 | 있음 | 오른쪽 | 작은 | 같음 | 켬 = acb · ac · act 600 | aria-pressed = checked | — | 같음 | 지도 API 없으면 비활성 + 툴팁 |
| S17-01-blink | [이벤트 깜박임] | 있음 | 같음 | 작은 | 같음 | 같음 | checked | — | 같음 | |
| S17-05-edit | [편집] ↔ [편집 중] | 있음 | 구분선 뒤 | 고스트 → 켬 | 같음 | 켬 = acb · ac | checked | 툴팁 | 같음 | 권한 없음 = 비활성 + "권한: camera.manage 필요" |
| S17-detach | 별도 창으로 분리 | 있음 | 맨 오른쪽 | 30 아이콘 | aria · 툴팁 "별도 창으로 분리" | tx2 | — | 툴팁 | 고침 | 캔버스 링크 → MultiMonitor 와 같이 창 배치 의도 `monitors.arrange {window: emap}`(S3). 이전에는 "다른 모니터로 옮기기"(다음 모니터로 최대화 · 모니터 1개면 비활성)였다. 늘 켬 |
| S17-05-status | 저장 상태 칩 | 추가 | 맨 끝 | 칩 | 보기 전용 · 바꾼 내용 n건 · 저장 중 · ✕ 저장 안 됨 · ✓ 저장됨 | 톤 | 기호 + 글자 | — | 같음 | 공통 규칙(저장 상태) |
| S17-failed | 저장 실패 띠 | 추가 | 도구줄 아래 | 띠 | ✕ 저장 실패 · 원인 · 시각 · 남은 요청 n건 · [다시 시도] [변경 버리기] | bb · rect | 기호 + 글자 | 있음 | 같음 | 화면 상태 "저장 실패" |
| S17-01 | 지도 틀(판) | 있음 | 둘레 14 | 틀 = ch · ln · 둥근 8 | — | ch · ln | — | — | 같음 | |
| S17-01 평면도 | 방 · 복도 · 정문(이미지) | 있음 | 같음 | 판에 맞춤 | — | 이미지 | — | — | 같음 | 대조 시험이 캔버스와 같은 그림을 PNG 로 올림 |
| S17-02 원 | 카메라 원 28 · 번호 | 있음 | 같음(map_x · y) | 28 · 2px 고리(편집 중 점선) | 번호 11.5 · 600 | 고리 ok · ev · rec, 바탕 pn | 배지(+8 · −20, 14px): 상태색 원 + inv 기호(이벤트 flag · 끊김 ✕ 선 · 알람 diamond) | — | 고침 | 배지 기호를 "!" 글리프에서 아이콘으로, 자리를 캔버스와 같게. 번호 = 오른쪽 목록 순서 — 5절 |
| S17-02 부채꼴 | 방향 · 시야각 | 있음 | 같음 | 길이 · 각 = 지도 API | — | ac 16% · 이벤트 ev 26% | — | — | 고침 | 캔버스 SVG(M10 45 L130 5 L130 85 Z)와 같은 이등변 삼각형(축 길이 = 거리). 이전에는 호(원호 부채꼴). 150° 이상만 호 — 5절. 끊김 카메라는 부채꼴 없음(showCone) |
| S17-02 이름표 | 이름 · 기호 · 상태 | 있음 | 원 오른쪽 아래(+18 · +8) | 11.5 | "로비 DomeCam1 · [flag] 모션 14:32:07" · "DomeCam3 · [✕] 끊김" | 이벤트 evt · 끊김 rect · 정상 tx2 | 기호 아이콘 + 글자 | — | 고침 | 기호를 넣고 이벤트 이름을 캔버스처럼 짧게("모션") |
| S17-02 깜박임 | 이벤트 원 깜박임 | 있음 | — | 3px 고리 | — | ev | 1Hz · 최대 10초 · 동작 줄이기면 고리만 | — | 같음 | |
| S17-03 | 하위 지역 핫스팟 | 있음 | 같음 | 점선 2 · 둥근 6 | "정문 구역 ›" · "카메라 4 · 이벤트 0" | ac · tx3 (이벤트면 ev · evt) | — | — | 같음 | |
| S17-04 | 미리보기 팝업 | 있음 | 같음(min(x+3%,72%) · clamp(y−30%)) | 236 · 영상 120 | 이름 · 시각(mono) · 상태 · [라이브] [재생] ✕ | pn · ln3(이벤트 ev) · 영상 띠 vov · vtx | 기호 아이콘(S17-04-status-icon) + "모션 감지 14:32:07 · 미확인" · "연결 끊김" · "정상", 신호 없음도 아이콘 + 글 | — | 고침 | 상태 줄의 글리프(! ✕ ●)를 아이콘으로 — 범례 · 목록 · 배지와 같은 기호. 영상은 ILiveSource(대조 시험에는 없어서 "영상 없음") |
| S17-legend | 범례 | 있음 | 왼쪽 아래 | 11.5 | 정상 · 이벤트 · 끊김 · 알람 · 시야각 | pn · ln · tx2 | SVG 기호 + 글자 | 있음(S17-01~04 지도 읽기) | 남김 | 알람(◆) 한 칸 더 · 이벤트 기호 = flag(화면 전체 같음) — 5절. 시험이 글 · 아이콘 4개 · 견본 14×8 · 자리를 본다 |
| S17-01-zoom | + − 맞춤 | 있음 | 오른쪽 아래 | 30 | aria 확대 · 축소 · 화면에 맞춤 | pn · ln2 · tx | — | 툴팁 | 같음 | 선 아이콘(테마 색) |
| 건물 상자 | 캠퍼스 보기 건물 | 있음 | 자동 배치 | 실선 2 · 둥근 6 | 이름 14 · "카메라 n · 하위 지도들 / 평면도 없음" · "[flag] 이벤트 n" | pn · ln3(이벤트 ev) · evt | 기호 아이콘 + 글자 | — | 고침 | 둘째 줄 덧붙임(bd.meta). 셋째 줄 "!" 를 이벤트 아이콘으로. 자리 · 크기는 자동 · 주차장도 눌린다 — 5절 |
| S17-02-head | 목록 제목 · 수 · ? | 있음 | 오른쪽 칸 위 | 40 | "이 지역 카메라" n | pn · ln | — | 있음(S17-02) | 남김 | 캔버스 "이 층 카메라" — 4절 |
| S17-02-list | 카메라 목록 행 | 있음 | 같음 | 행 31 | 이름 12.5 · 오른쪽 11.5 | sel + 왼쪽 3px ac | SVG 기호(● flag ✕ ◆) + 상태 글 | — | 고침 | 오른쪽 글 = 짧은 이벤트 이름("모션") · 끊김 · 알람, 정상이면 설치 자리(PRD cameras.description, 캔버스 BulletCam1 "101호", 행 40% 까지). 평면도 없는 지도에는 "지도에 없음" 을 붙이지 않는다 |
| S17-03-list | 하위 지역 목록 | 있음 | 오른쪽 칸 위 | 행 31 | 이름 · "n대 · 이벤트 n" | 같음 | 기호 + 글자 | 있음(S17-03) | 남김 | 캔버스 제목 "건물" — 4절 |
| S17-01-state | 판 안 상태 카드 | 있음 | 판 가운데 | 최대 360 | 빈 · 오류 · 불러오는 중 | pn · ln2 / bb · bl · rect / rs | ✕ · ○ 아이콘 + 글자 | 빈 상태에 있음 | 고침 | 빈 카드 제목 "평면도 없음 · 본관동 2층"(부모가 평면도 없는 묶음이면 부모 이름을 앞에 — 이전 "· 2층"). 안내 한 줄 |
| S17-05 | 편집 칸 | 있음 | 오른쪽 칸 아래 | 둘레 12 | 편집 ? · [평면도 바꾸기] [하위 지역 그리기] · 안내 · [취소] [저장] | ln 위 테두리 | — | 있음(S17-05) | 남김 | 하위 지역 고르기 · 방향 · 시야각 · 거리 칸 추가(설계 S17-05) — 5절 |
| S17-05-save | [저장] | 있음 | 오른쪽 맞춤 · [취소] 뒤 | 주 버튼 | 저장 | ac · inv 600 | — | 툴팁 | 고침 | 캔버스처럼 늘 켬(이전: 바꾼 것 없으면 이유 없이 비활성). 바꾼 것 없으면 툴팁 "바꾼 내용이 없습니다 — 누르면 편집을 끝냅니다", 누르면 요청 없이 편집 끝(toggleEdit) |
| S17-05 손잡이 | 부채꼴 끝 · 양옆 손잡이 | 있음 | 고른 카메라 부채꼴 | 반지름 5 | — | pn · ac 2px | — | 편집 ? 에 설명 | 고침 | 이번에 넣음: 끝 = 방향 · 거리(1% 걸음), 양옆 = 시야각(5°~360°). 편집 칸 숫자와 같이 움직인다 |
| S17-failed 머리 | "저장 실패" | 있음 | 띠 왼쪽 | 13 · 600 | 저장 실패 | rect | x-circle-fill 아이콘 + 글 | — | 고침 | "✕" 글리프를 아이콘으로 |

## 3. 화면 상태 대조표
| 상태(캔버스) | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 평면도(f1, 처음 상태) | `EmapFidelity.F1PlanWithPreview` | 같음 | 같음 | EMap-f1-after.png |
| 캠퍼스(campus) | `EmapFidelity.CampusBuildings` | 같음(자리 자동) · 층 단추 있음 | 고침 | EMap-campus-after.png — 층 단추(캠퍼스 켬)가 보인다 |
| 빈 상태(f2 평면도 없음) | `EmapFidelity.EmptyFloor` | 같음 | 고침 | EMap-empty-after.png — 제목 "평면도 없음 · 본관동 2층" · 안내 한 줄 |
| 불러오는 중(b1 load) | `EmapFidelity.LoadingThenErrorThenRetry` | 같음 | 같음 | EMap-loading-after.png |
| 오류(b1 error · 시도 n회) | 같은 시험 | 같음 | 같음 | EMap-error-after.png |
| 편집(edit) | `EmapFidelity.EditMode` | 점선 고리(화소로 셈) · [저장] 켬 · 손잡이 + 칸 추가, 미리보기는 닫힘 | 남김 | EMap-edit-after.png — 캔버스는 편집 중에도 1번 미리보기를 둔다(5절) |
| 권한 없음 | `EmapTest.NoPermissionDisablesEditWithTooltip` | 캔버스에 없음 | 같음 | [편집] · [평면도 올리기] 숨기지 않고 비활성 + 권한 툴팁, 칩 "보기 전용" |
| 서버 전환 중 | 세션 Reconnecting(`switching()`) | 캔버스에 없음 | 같음 | 편집 · 저장 잠금 + 툴팁, 칩 "⟳ 서버 전환 중 · 변경 잠김", 전환 뒤 보류한 저장 다시 보냄 |
| 저장 실패 | `EmapTest.SaveFailureKeepsDraftThenRetryOrDiscard` | 캔버스에 없음 | 같음 | 띠 S17-failed · 초안 유지 · [다시 시도](남은 요청부터) · [변경 버리기] |
| 화면 전체 오류 · 빈(지역 없음) | `EmapTest.ErrorStatesAndRetry` | 캔버스에 없음 | 같음 | ScreenState 오류(시도 n회 · 다시 시도) · 빈(지역 · 그룹 열기) |

## 4. DCLogic 핸들러 대조(핸들러별 구현 여부)
| 핸들러(캔버스) | 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|
| `f.pick`(층 단추) | `go(v)`: view = v, sel = v === 'f1' ? s.sel : '' — 고른 카메라는 f1 에만 있으므로 "보던 층을 다시 누르면 sel 유지, 다른 지도로 가면 sel 비움, 돌아와도 비어 있음" | `S17-01-floor-<id>` → openMap: 같은 지도면 아무것도 닫지 않고, 다른 지도면 closePreview | 됨 | HierarchyNavigation(f1 다시 누름 = 미리보기 유지 · 캠퍼스 = 닫힘 · 다시 1층 = 빈 sel) |
| `goUp`(상위 지역) | view = V.up | `S17-01-up` → openMap(parent) | 됨 | HierarchyNavigation |
| `goGate`(핫스팟) | view = gate | 판 핫스팟 클릭 → hotspotClicked → openMap | 됨 | HierarchyNavigation |
| `bd.pick`(건물 상자) | view = f1 · annex, 주차장은 대상 없음(아무 일 없음) | 건물 상자 클릭 → openMap(모든 하위 지역 — 주차장도) | 다름 | OpensFirstRootAsCampusWithSubMapBoxes — 5절 |
| `c.pick`(카메라 원) | sel = n | 원 클릭 → selectCamera(미리보기 · 선택 고리 · 목록 행 선택) | 됨 | PreviewAndIntents · WireframeHandlersToggleZoomCloseSel |
| `l.pick`(목록 행) | sel = n / 캠퍼스 목록은 view | `S17-02-list` → selectCamera, `S17-03-list` → openMap | 됨 | PreviewAndIntents · HierarchyNavigation |
| `closeSel`(✕) | sel = '' | `S17-04-close` · 빈 곳 클릭 → closePreview | 됨 | WireframeHandlersToggleZoomCloseSel |
| 미리보기 [라이브] · [재생] 링크 | Main · Playback 으로 | 의도 `live.focusCamera` · `playback.open`(이벤트 5초 전) | 됨 | PreviewAndIntents |
| `toggleCones` | cones = !cones | `S17-01-cones` checked → 부채꼴 | 됨 | WireframeHandlersToggleZoomCloseSel |
| `toggleBlink` | blink = !blink | `S17-01-blink` → 깜박임 | 됨 | 같음 · BlinkFollowsToggleAndReducedMotion |
| `toggleEdit`(도구줄 · [취소] · [저장]) | edit = !edit | [편집] 켬 = 편집 시작 · 끔/[취소] = 버림 + 10초 되돌리기 · [저장] = PUT 후 끝, 바꾼 것 없으면 요청 없이 끝 | 됨(+ 저장 · 되돌리기) | EditToggleOffAndCancelDiscardWithUndoToast · EditDropMoveConeAndSave · SaveWithoutChangesJustEndsEdit |
| `startEdit`(빈 카드 [평면도 올리기]) | edit = true | `S17-01-state-action` → setEditing(true) | 됨 | EditToggleOffAndCancelDiscardWithUndoToast |
| `zoomIn` · `zoomOut` · `zoomFit` | ±0.25(0.75~2) · 1 | `S17-01-zoom-*` · 휠 | 됨 | WireframeHandlersToggleZoomCloseSel |
| `retry`(b1 오류) | load → error, tries + 1 | `S17-01-state-retry` → 불러오는 중 → 오류 "시도 n회" | 됨 | LoadingThenErrorThenRetry · ErrorStatesAndRetry |
| 별도 창으로 분리 링크 | MultiMonitor 로 | `S17-detach` → 의도 `monitors.arrange {window: emap}`(창 배치 S3) — 모니터 수와 관계없이 늘 켬 | 됨 | WireframeHandlersToggleZoomCloseSel(누름 → 의도, 어느 PC 에서나) · F1PlanWithPreview |
| [평면도 바꾸기] · [하위 지역 그리기](캔버스 핸들러 없음) | — | 파일 고르기(PNG · SVG ≤ 20 MB) · 영역 그리기 → 초안 | 됨 | PlanUploadRejectsOver20MbAndUploads · DrawHotspotForChildRegionAndSave |
| 부채꼴 손잡이 끌기(캔버스 편집 ? 설명 · 설계 S17-05 "방향 · 거리 · 시야각 조절") | — | 고른 카메라의 끝 = 방향 · 거리, 양옆 = 시야각 → 초안(coneEdited) · 편집 칸 숫자 | 됨 | ConeHandlesSetDirectionRangeAndFov · ConeHandlesOnlyForSelectedWhileEditing |
| `setTheme`(AppBar) | theme | 공용 AppBar — 테마 바뀌면 다시 칠함 | 공용 | — |

## 5. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| (AppBar) | 도구 창에는 AppBar 가 없다(대조 PNG 는 위 72px 빈 띠) | 설계: E-map 은 "창" 메뉴의 분리 가능한 별도 창. AppBar 는 공용 부품 |
| S17-01-path · 층 | "캠퍼스 › 본관동 › 1층" · 층 단추 첫 칸 "본관동" · 캠퍼스 보기 층 단추 "캠퍼스 · 본관동 · 별관동 · 주차장"(캔버스 "캠퍼스 · 1층 · 2층 · 지하 B1") | 지도 = 지역 트리 노드. 캔버스는 "본관동 1층" 을 한 노드로 그리고 층 단추를 모든 보기에 같게 박았다(데이터 차이). 클라이언트 층 단추 = 부모 + 형제, 최상위는 최상위 + 자기 하위 |
| 빈 카드 제목 | 정문 구역 · 별관동은 캔버스와 같고, 부모가 평면도 없는 묶음일 때만 부모 이름을 붙인다 | 캔버스 이름("본관동 2층")은 노드 이름이지만 클라이언트 노드는 "2층" — 어느 건물인지 보이게 부모를 붙인다. 오류 카드("지하 B1 · …")는 캔버스처럼 노드 이름만 |
| S17-02 번호 · 목록 순서 | 원 번호 = 오른쪽 목록 순서(놓인 것 먼저, 이름 순) | 캔버스 번호는 예시 정의 순서. 실제 데이터에는 순서 열이 없다 — 목록과 지도를 같은 번호로 잇는다 |
| S17-02-head | "이 지역 카메라"(캔버스 층 지도에서는 "이 층 카메라") | 설계 문서 S17-02 표의 이름. 지역에는 층 · 건물 유형 열이 없다(PRD regions) |
| S17-03-list | 제목 "하위 지역"(캔버스 캠퍼스 목록 "건물") | 같은 이유 — 하위 노드가 건물인지 모른다 |
| 건물 상자 | 자리 · 크기 자동 배치, "진입 도로" 없음 | 캠퍼스에 평면도 · 서버 핫스팟이 없을 때의 자동 상자. 도로 등은 평면도 그림으로 올린다 |
| S17-legend · 상태 기호 전체 | 알람(◆) 한 칸 더. 이벤트 기호는 캔버스 "!" 대신 flag 아이콘 — 범례 · 목록 · 원 배지 · 이름표 · 건물 상자 · 미리보기 모두 같은 아이콘(record-fill · flag-fill · x-circle-fill · diamond-fill) | 디자인 시스템 3절: 이벤트 = flag(⚑), "문서 · 캔버스의 기호는 표기법이고 앱에서는 SVG 아이콘으로 그린다". 설계 S17-02 의 "! 이벤트" 도 표기법으로 읽는다. 이전에는 원 배지 · 미리보기만 "!" 글리프여서 한 화면에 두 기호가 섞였다 — 이번에 하나로. 아이콘 묶음(공용)에 "!" 모양이 없어 flag 를 쓴다 |
| S17-02 부채꼴 | 시야각 150° 이상은 삼각형 대신 호 | 삼각형은 150° 를 넘으면 먼 변이 끝없이 넓어진다(어안 · 파노라마) |
| 건물 상자 주차장 | 캔버스 주차장은 눌러도 아무 일 없음(bd.pick 빈 함수 · l.pick null) — 클라이언트는 모든 하위 지역 상자 · 목록 행이 그 지도를 연다 | 캔버스 예시에 주차장 보기가 없을 뿐이다. 클라이언트에서는 지역마다 지도가 있다(평면도가 없으면 빈 카드 + 카메라 목록) |
| 편집 상태 미리보기 | 캔버스는 편집 중에도 1번 미리보기(sel)가 열려 있다 — 클라이언트는 편집을 켜면 미리보기를 닫는다 | 편집 중 원 클릭 = 방향 · 손잡이 대상 고르기(S17-05). 미리보기 팝업이 판을 덮으면 손잡이 · 끌어 놓기를 가린다 |
| 저장 상태 칩 | "✕ 저장 안 됨" · "✓ 저장됨" · "⟳ 서버 전환 중" 은 글리프 | 공용 칩(camera_settings::setChip)이 글만 받는다 — 공용 변경 요청으로 남김 |
| S17-04 영상 | 시험에는 영상이 없어 "영상 없음" | ILiveSource 가 없는 offscreen 시험. 실행 중에는 VideoWidget |
| S17-01-plan | 지도 API 가 없으면 칩 · 시야각 · 평면도 칸 비활성 + "서버 준비 중" 툴팁 | 서버 기능(PRD 에 지도 API 없음) |
| S17-05 | 하위 지역 고르기 · 방향 · 시야각 · 거리 칸 · 고른 카메라 줄 추가 | 설계 S17-05 "방향 · 거리 · 시야각 조절" — 판 위 손잡이(이번에 넣음)와 함께 숫자로도 맞춘다(키보드 · 정밀 값) |

## 6. 전후 이미지
- img/emap/EMap-f1-before.png(이전 구현) · EMap-f1-after.png
- img/emap/EMap-campus-after.png · EMap-empty-after.png · EMap-loading-after.png · EMap-error-after.png · EMap-edit-after.png
- 만든 방법: `NVR_TEST_GRAB_DIR=<폴더> ctest -R EmapFidelity` → `scripts/e2e-compare.ps1 -Board EMap -Client <폴더>/emap-<상태>.png -State '{\"view\":\"campus\"}' -Out …`
  (PowerShell 에서 다른 powershell 로 JSON 을 넘길 때는 큰따옴표를 `\"` 로 — 아니면 상태가 무시되어 캔버스가 처음 상태로 그려진다)

## 7. 다룬 SB 흐름 · 시나리오
- SB3 알람 처리의 "어디서" 확인 · S16-02 인접 카메라 → apps/nvr-client/e2e/scenarios/s17-emap.json(실서버 · 헤디드, 이번 카드에서는 돌리지 않음)
  — 지역 만들기(S11) → emap.open → 평면도 없음 카드 → [카메라 배치하기](startEdit) → 목록 행을 판으로 끌기 → [편집 중] 끄기 = 버림 +
  10초 되돌리기 → 되돌리기 → [저장] → toggleBlink · zoomIn ×2 · zoomFit → 목록 행 = 미리보기 → ✕ closeSel → 캔버스 비교 → 지역 삭제
