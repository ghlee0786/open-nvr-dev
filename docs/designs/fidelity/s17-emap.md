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
| S17-01-floors | 층 단추(seg) | 있음 | 같음 | seg 2px 안쪽 | 형제 지도 이름 | bg · ln2 · acb · act | 켬 = acb 바탕 | — | 같음 | 부모 + 형제(캔버스 캠퍼스 · 1층 · 2층 · B1) |
| S17-01-plan | 칩 "평면도 · 시야각 서버 준비 중" | 추가 | 층 단추 뒤 | 칩 | — | tx3 | — | 툴팁 = 엔드포인트 | 남김 | 지도 API 없을 때만 — 4절 |
| S17-01-cones | [시야각] 켬 · 끔 | 있음 | 오른쪽 | 작은 | 같음 | 켬 = acb · ac · act 600 | aria-pressed = checked | — | 같음 | 지도 API 없으면 비활성 + 툴팁 |
| S17-01-blink | [이벤트 깜박임] | 있음 | 같음 | 작은 | 같음 | 같음 | checked | — | 같음 | |
| S17-05-edit | [편집] ↔ [편집 중] | 있음 | 구분선 뒤 | 고스트 → 켬 | 같음 | 켬 = acb · ac | checked | 툴팁 | 같음 | 권한 없음 = 비활성 + "권한: camera.manage 필요" |
| S17-detach | 다른 모니터로(별도 창 분리) | 있음 | 맨 오른쪽 | 30 아이콘 | aria "다른 모니터로 옮기기" | tx2 | — | 툴팁 | 같음 | E-map 은 이미 별도 창 → 다음 모니터로 최대화. 모니터 1개면 비활성 + 툴팁 |
| S17-05-status | 저장 상태 칩 | 추가 | 맨 끝 | 칩 | 보기 전용 · 바꾼 내용 n건 · 저장 중 · ✕ 저장 안 됨 · ✓ 저장됨 | 톤 | 기호 + 글자 | — | 같음 | 공통 규칙(저장 상태) |
| S17-failed | 저장 실패 띠 | 추가 | 도구줄 아래 | 띠 | ✕ 저장 실패 · 원인 · 시각 · 남은 요청 n건 · [다시 시도] [변경 버리기] | bb · rect | 기호 + 글자 | 있음 | 같음 | 화면 상태 "저장 실패" |
| S17-01 | 지도 틀(판) | 있음 | 둘레 14 | 틀 = ch · ln · 둥근 8 | — | ch · ln | — | — | 같음 | |
| S17-01 평면도 | 방 · 복도 · 정문(이미지) | 있음 | 같음 | 판에 맞춤 | — | 이미지 | — | — | 같음 | 대조 시험이 캔버스와 같은 그림을 PNG 로 올림 |
| S17-02 원 | 카메라 원 28 · 번호 | 있음 | 같음(map_x · y) | 28 · 2px 고리 | 번호 11.5 · 600 | 고리 ok · ev · rec, 바탕 pn | 배지 ! ✕ ◆ + 이름표 글 | — | 같음 | 번호 = 오른쪽 목록 순서 — 4절 |
| S17-02 부채꼴 | 방향 · 시야각 | 있음 | 같음 | 길이 · 각 = 지도 API | — | ac 16% · 이벤트 ev 26% | — | — | 같음 | 끊김 카메라는 부채꼴 없음(showCone) |
| S17-02 이름표 | 이름 · 상태 | 있음 | 원 오른쪽 아래 | 11.5 | "로비 DomeCam1 · 모션 감지 14:32:07" | 이벤트 evt · 끊김 rect · 정상 tx2 | 기호 + 글자 | — | 같음 | 이벤트 유형 이름은 라이브와 같다("모션 감지") |
| S17-02 깜박임 | 이벤트 원 깜박임 | 있음 | — | 3px 고리 | — | ev | 1Hz · 최대 10초 · 동작 줄이기면 고리만 | — | 같음 | |
| S17-03 | 하위 지역 핫스팟 | 있음 | 같음 | 점선 2 · 둥근 6 | "정문 구역 ›" · "카메라 4 · 이벤트 0" | ac · tx3 (이벤트면 ev · evt) | — | — | 같음 | |
| S17-04 | 미리보기 팝업 | 있음 | 같음(min(x+3%,72%) · clamp(y−30%)) | 236 · 영상 120 | 이름 · 시각(mono) · 상태 · [라이브] [재생] ✕ | pn · ln3(이벤트 ev) · 영상 띠 vov · vtx | "! 모션 감지 14:32:07 · 미확인" · "✕ 연결 끊김" · "● 정상" | — | 같음 | 영상은 ILiveSource(대조 시험에는 없어서 "영상 없음") |
| S17-legend | 범례 | 있음 | 왼쪽 아래 | 11.5 | 정상 · 이벤트 · 끊김 · 알람 · 시야각 | pn · ln · tx2 | SVG 기호 + 글자 | 있음(S17-01~04 지도 읽기) | 남김 | 알람(◆) 한 칸 더 · 기호는 SVG — 4절 |
| S17-01-zoom | + − 맞춤 | 있음 | 오른쪽 아래 | 30 | aria 확대 · 축소 · 화면에 맞춤 | pn · ln2 · tx | — | 툴팁 | 같음 | 선 아이콘(테마 색) |
| 건물 상자 | 캠퍼스 보기 건물 | 있음 | 자동 배치 | 실선 2 · 둥근 6 | 이름 14 · "카메라 n · 하위 지도들 / 평면도 없음" · "! 이벤트 n" | pn · ln3(이벤트 ev) · evt | 기호 + 글자 | — | 고침 | 둘째 줄 덧붙임(bd.meta)을 이번에 넣음. 자리 · 크기는 자동 — 4절 |
| S17-02-head | 목록 제목 · 수 · ? | 있음 | 오른쪽 칸 위 | 40 | "이 지역 카메라" n | pn · ln | — | 있음(S17-02) | 남김 | 캔버스 "이 층 카메라" — 4절 |
| S17-02-list | 카메라 목록 행 | 있음 | 같음 | 행 31 | 이름 12.5 · 오른쪽 11.5 | sel + 왼쪽 3px ac | SVG 기호(● ! ✕ ◆) + 상태 글 | — | 고침 | 평면도 없는 지도의 "지도에 없음" 글을 뺌(캔버스 f2 · b1) |
| S17-03-list | 하위 지역 목록 | 있음 | 오른쪽 칸 위 | 행 31 | 이름 · "n대 · 이벤트 n" | 같음 | 기호 + 글자 | 있음(S17-03) | 남김 | 캔버스 제목 "건물" — 4절 |
| S17-01-state | 판 안 상태 카드 | 있음 | 판 가운데 | 최대 360 | 빈 · 오류 · 불러오는 중 | pn · ln2 / bb · bl · rect / rs | ✕ · ○ 아이콘 + 글자 | 빈 상태에 있음 | 고침 | 빈 카드의 안내 줄이 두 줄로 접히던 것을 한 줄로 |
| S17-05 | 편집 칸 | 있음 | 오른쪽 칸 아래 | 둘레 12 | 편집 ? · [평면도 바꾸기] [하위 지역 그리기] · 안내 · [취소] [저장] | ln 위 테두리 | — | 있음(S17-05) | 남김 | 하위 지역 고르기 · 방향 · 시야각 · 거리 칸 추가(설계 S17-05) — 4절 |

## 3. 화면 상태 대조표
| 상태(캔버스) | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 평면도(f1, 처음 상태) | `EmapFidelity.F1PlanWithPreview` | 같음 | 같음 | EMap-f1-after.png |
| 캠퍼스(campus) | `EmapFidelity.CampusBuildings` | 같음(자리 자동) | 고침 | EMap-campus-after.png |
| 빈 상태(f2 평면도 없음) | `EmapFidelity.EmptyFloor` | 같음 | 고침 | EMap-empty-after.png — 안내 한 줄 |
| 불러오는 중(b1 load) | `EmapFidelity.LoadingThenErrorThenRetry` | 같음 | 같음 | EMap-loading-after.png |
| 오류(b1 error · 시도 n회) | 같은 시험 | 같음 | 같음 | EMap-error-after.png |
| 편집(edit) | `EmapFidelity.EditMode` | 같음 + 칸 추가 | 남김 | EMap-edit-after.png |
| 권한 없음 | `EmapTest.NoPermissionDisablesEditWithTooltip` | 캔버스에 없음 | 같음 | [편집] · [평면도 올리기] 숨기지 않고 비활성 + 권한 툴팁, 칩 "보기 전용" |
| 서버 전환 중 | 세션 Reconnecting(`switching()`) | 캔버스에 없음 | 같음 | 편집 · 저장 잠금 + 툴팁, 칩 "⟳ 서버 전환 중 · 변경 잠김", 전환 뒤 보류한 저장 다시 보냄 |
| 저장 실패 | `EmapTest.SaveFailureKeepsDraftThenRetryOrDiscard` | 캔버스에 없음 | 같음 | 띠 S17-failed · 초안 유지 · [다시 시도](남은 요청부터) · [변경 버리기] |
| 화면 전체 오류 · 빈(지역 없음) | `EmapTest.ErrorStatesAndRetry` | 캔버스에 없음 | 같음 | ScreenState 오류(시도 n회 · 다시 시도) · 빈(지역 · 그룹 열기) |

## 4. DCLogic 핸들러 대조(핸들러별 구현 여부)
| 핸들러(캔버스) | 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|
| `f.pick`(층 단추) | view = 그 지도, sel 비움(f1 은 유지) | `S17-01-floor-<id>` → openMap · closePreview | 됨 | HierarchyNavigation |
| `goUp`(상위 지역) | view = V.up | `S17-01-up` → openMap(parent) | 됨 | HierarchyNavigation |
| `goGate`(핫스팟) | view = gate | 판 핫스팟 클릭 → hotspotClicked → openMap | 됨 | HierarchyNavigation |
| `bd.pick`(건물 상자) | view = f1 · annex | 건물 상자 클릭 → openMap | 됨 | OpensFirstRootAsCampusWithSubMapBoxes |
| `c.pick`(카메라 원) | sel = n | 원 클릭 → selectCamera(미리보기 · 선택 고리 · 목록 행 선택) | 됨 | PreviewAndIntents · WireframeHandlersToggleZoomCloseSel |
| `l.pick`(목록 행) | sel = n / 캠퍼스 목록은 view | `S17-02-list` → selectCamera, `S17-03-list` → openMap | 됨 | PreviewAndIntents · HierarchyNavigation |
| `closeSel`(✕) | sel = '' | `S17-04-close` · 빈 곳 클릭 → closePreview | 됨 | WireframeHandlersToggleZoomCloseSel |
| 미리보기 [라이브] · [재생] 링크 | Main · Playback 으로 | 의도 `live.focusCamera` · `playback.open`(이벤트 5초 전) | 됨 | PreviewAndIntents |
| `toggleCones` | cones = !cones | `S17-01-cones` checked → 부채꼴 | 됨 | WireframeHandlersToggleZoomCloseSel |
| `toggleBlink` | blink = !blink | `S17-01-blink` → 깜박임 | 됨 | 같음 · BlinkFollowsToggleAndReducedMotion |
| `toggleEdit`(도구줄 · [취소] · [저장]) | edit = !edit | [편집] 켬 = 편집 시작 · 끔/[취소] = 버림 + 10초 되돌리기 · [저장] = PUT 후 끝 | 됨(+ 저장 · 되돌리기) | EditToggleOffAndCancelDiscardWithUndoToast · EditDropMoveConeAndSave |
| `startEdit`(빈 카드 [평면도 올리기]) | edit = true | `S17-01-state-action` → setEditing(true) | 됨 | EditToggleOffAndCancelDiscardWithUndoToast |
| `zoomIn` · `zoomOut` · `zoomFit` | ±0.25(0.75~2) · 1 | `S17-01-zoom-*` · 휠 | 됨 | WireframeHandlersToggleZoomCloseSel |
| `retry`(b1 오류) | load → error, tries + 1 | `S17-01-state-retry` → 불러오는 중 → 오류 "시도 n회" | 됨 | LoadingThenErrorThenRetry · ErrorStatesAndRetry |
| 별도 창으로 분리 링크 | MultiMonitor | `S17-detach` → 다음 모니터로 최대화(없으면 비활성 + 툴팁) | 됨 | WireframeHandlersToggleZoomCloseSel |
| [평면도 바꾸기] · [하위 지역 그리기](캔버스 핸들러 없음) | — | 파일 고르기(PNG · SVG ≤ 20 MB) · 영역 그리기 → 초안 | 됨 | PlanUploadRejectsOver20MbAndUploads · DrawHotspotForChildRegionAndSave |
| `setTheme`(AppBar) | theme | 공용 AppBar — 테마 바뀌면 다시 칠함 | 공용 | — |

## 5. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| (AppBar) | 도구 창에는 AppBar 가 없다(대조 PNG 는 위 72px 빈 띠) | 설계: E-map 은 "창" 메뉴의 분리 가능한 별도 창. AppBar 는 공용 부품 |
| S17-01-path · 층 | "캠퍼스 › 본관동 › 1층" · 층 단추 첫 칸 "본관동" | 지도 = 지역 트리 노드. 캔버스는 "본관동 1층" 을 한 노드로 그렸다(데이터 차이) |
| S17-02 번호 · 목록 순서 | 원 번호 = 오른쪽 목록 순서(놓인 것 먼저, 이름 순) | 캔버스 번호는 예시 정의 순서. 실제 데이터에는 순서 열이 없다 — 목록과 지도를 같은 번호로 잇는다 |
| S17-02-head | "이 지역 카메라"(캔버스 층 지도에서는 "이 층 카메라") | 설계 문서 S17-02 표의 이름. 지역에는 층 · 건물 유형 열이 없다(PRD regions) |
| S17-03-list | 제목 "하위 지역"(캔버스 캠퍼스 목록 "건물") | 같은 이유 — 하위 노드가 건물인지 모른다 |
| 건물 상자 | 자리 · 크기 자동 배치, "진입 도로" 없음 | 캠퍼스에 평면도 · 서버 핫스팟이 없을 때의 자동 상자. 도로 등은 평면도 그림으로 올린다 |
| S17-legend | 알람(◆) 한 칸 더, 기호는 SVG 아이콘(flag-fill · x-circle-fill · diamond-fill · record-fill) | 처리 안 된 알람을 따로 보인다(S16 연동). 디자인 시스템: 상태 기호를 글자 글리프로 쓰지 않는다 |
| S17-04 영상 | 시험에는 영상이 없어 "영상 없음" | ILiveSource 가 없는 offscreen 시험. 실행 중에는 VideoWidget |
| S17-01-plan | 지도 API 가 없으면 칩 · 시야각 · 평면도 칸 비활성 + "서버 준비 중" 툴팁 | 서버 기능(PRD 에 지도 API 없음) |
| S17-05 | 하위 지역 고르기 · 방향 · 시야각 · 거리 칸 · 고른 카메라 줄 추가 | 설계 S17-05 "방향 · 거리 · 시야각 조절" — 캔버스는 판 위 손잡이로만 그렸다(손잡이 끌기는 다음 단계) |

## 6. 전후 이미지
- img/emap/EMap-f1-before.png(이전 구현) · EMap-f1-after.png
- img/emap/EMap-campus-after.png · EMap-empty-after.png · EMap-loading-after.png · EMap-error-after.png · EMap-edit-after.png
- 만든 방법: `NVR_TEST_GRAB_DIR=<폴더> ctest -R EmapFidelity` → `scripts/e2e-compare.ps1 -Board EMap -Client <폴더>/emap-<상태>.png -State '{\"view\":\"campus\"}' -Out …`
  (PowerShell 에서 다른 powershell 로 JSON 을 넘길 때는 큰따옴표를 `\"` 로 — 아니면 상태가 무시되어 캔버스가 처음 상태로 그려진다)

## 7. 다룬 SB 흐름 · 시나리오
- SB3 알람 처리의 "어디서" 확인 · S16-02 인접 카메라 → apps/nvr-client/e2e/scenarios/s17-emap.json(실서버 · 헤디드, 이번 카드에서는 돌리지 않음)
  — 지역 만들기(S11) → emap.open → 평면도 없음 카드 → [카메라 배치하기](startEdit) → 목록 행을 판으로 끌기 → [편집 중] 끄기 = 버림 +
  10초 되돌리기 → 되돌리기 → [저장] → toggleBlink · zoomIn ×2 · zoomFit → 목록 행 = 미리보기 → ✕ closeSel → 캔버스 비교 → 지역 삭제
