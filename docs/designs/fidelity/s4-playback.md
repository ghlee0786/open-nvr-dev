# S4 재생 — 대조 기록

## 1. 기준
- 보드: Playback.dc.html(S4 재생) · 캔버스 1440×900 · 배율 1(클라이언트 PNG 96 dpi)
- 문서: 설계 문서 "S4 재생" 요소 표(S4-01 ~ S4-14) · 공통 규칙(권한 · 화면 상태 · 위험 동작) · 디자인 시스템 3(의미 색 · 모양) ·
  4(글자) · 5(크기) · 7(아이콘 — 글리프 금지) · 11절(버튼 3종 · 배지 · 토스트)
- 클라이언트: 브랜치 cs/s4-playback(기준 client-batch e27a3c7) · 1차 74d4f8e · 2차(화면 전용 타임라인 · 남긴 차이 해소)
- 찍는 법(화면 없이): `NVR_GRAB_DIR=<폴더>` 로 `ctest -R PlaybackGrab` → `playback-{normal,loading,norec,calendar}-dark.png` ·
  `playback-normal-light.png`(주 창 1440×900 · 캔버스와 같은 가짜 데이터 — 카메라 8 · 지역 6 · 레인 4 · 깃발 18 · 달력).
  비교 = `scripts/e2e-compare.ps1 -Board S4 -Client <png> [-State loading|"녹화 없는 날"|'{"cal":true}']`.
  시험 파일 `apps/nvr-client/tests/screens_playback/playback_grab_test.cpp`(NVR_GRAB_DIR 없으면 건너뜀).

## 2. DCLogic 핸들러 대조표
| 핸들러 | 캔버스 요소 | 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|
| toggleCal | S4-02 날짜 단추 | cal = !cal | `showCalendar()` — 열려 있으면 닫기(팝업 `WA_NoMouseReplay` 로 단추 재클릭 = 닫기만) · Ctrl+D | 고침 | ToggleCalendarAndPickDay |
| calDays[d].pick | 달력 날 | 지난 · 보존 안 지난 날만 day = d · cal 닫기 · view normal | 오지 않은 날 · `purged` · `!allowed` 비활성(+ 취소선 · aria "보존기간 지남" / "재생 범위 밖"), 고르면 닫고 그날 같은 시각 | 고침 | ToggleCalendarAndPickDay · PlaybackLogic.CalendarAllowedPurged |
| toggleGoto | S4-03 시각 · [이동] | go = !go | `showGoto()` 열기 · 닫기, [이동] · Enter = 알아들으면 이동 후 닫기 / 못 알아들으면 `state=error` 테두리 + 알림 | 고침 | ToggleGoto |
| speeds[v].pick | S4-09 12단계 | speed = v → S4-04 배지 · 타일 "▶ v×" | 12단계(0.25 삭제), 배지 4종 + I-frame 이면 evt/wl 칩, 타일 머리 배속 즉시 | 고침 | SpeedAndScalePick · SpeedButtonsAndBadge |
| scales[k].pick | S4-10 축척 | scale = k → 눈금 · 구간 | 화면 전용 타임라인(`PlaybackTimeline`) · 9단계(`S4-10-<k>`, 4h · 5m 포함) · 눈금 간격 = 캔버스 stepMin · + − · 휠 · 줄바꿈 배치(FlowRow) | 고침 | SpeedAndScalePick · PlaybackLanes.ScalesAndTicks · PlaybackTimelineWidget.LoadingPlayheadClickWheel |
| prevDay · nextDay | 녹화 없음 상자 | day ± 1 | `S4-11-prevDay` · `S4-11-nextDay`(내일이면 비활성) | 같음 | NoRecordingDay |
| toggleRange | S4-14 [범위만] | range = !range | 보이는 축척 안 깃발만 | 같음 | PanelRangeAndFilters |
| togglePanel | S4-14 » · « | panel ↔ 38px 레일 | `toggleEventPanel()` · N · 포커스가 열린 쪽 단추로 | 같음(아이콘 고침) | PanelRangeAndFilters |
| setTheme | AppBar | theme | 공용(AppBar) — 화면은 `themeChanged` 에 아이콘 · 글 · 카드 다시 칠함 | 같음 | (그림) playback-normal-light |
| demos[].pick | 상태 보기 | 검토용 | 제품에 없음 — 세 상태는 실제 데이터로 재현(평상 · 불러오는 중 · 녹화 없는 날) | 해당 없음 | PlaybackGrab |

요소 표가 정한 동작(캔버스에 핸들러 없음):

| 요소 | 동작 | 구현 | 시험 |
|---|---|---|---|
| S4-01 분할 | 1 · 2×2 · 3×3 · 4×4, 넘치면 늘림(최대 16) | 같음(작은 단추로 고침) | DropAndSplit |
| S4-05 동기 | 켬/끔(끄면 고른 타일만) | 같음 | DropAndSplit |
| S4-05 디지털 줌(Z) | 고른 타일 1 → 2 → 4 → 1(가운데 확대, 타일 "줌 n×" 칩) · Z = 화면 안 단축키(`S4-key-zoom`) | 새로 | ZoomAndSnapshot · CtrlZUndoesLayoutChange |
| S4-05 스냅샷(S) | `POST /snapshots/save` 허가 뒤 워터마크 넣어 PNG 저장 · 404 = 서버 준비 중 · EXPORT 없으면 비활성 | 새로 | ZoomAndSnapshot · PermissionDisabledWithTooltip |
| S4-05 북마크(B) | `POST /bookmarks` · 404 = 서버 준비 중 · 실패 = `save_failed` + 다시 누르면 다시 시도 · BOOKMARK 없으면 비활성 | 고침 | Bookmarks · PermissionDisabledWithTooltip |
| S4-05 내보내기(X) | export.open(고른 구간 또는 보이는 구간) · EXPORT 없으면 비활성 | 고침 | ExportIntent · PermissionDisabledWithTooltip |
| S4-06 지역/그룹/전체 | 서버 지역 · 그룹 계층(공용 tree_model), 없으면 그 단추 비활성 + "서버 준비 중" | 새로 | CameraTreeModesAndPermission |
| S4-06 폴더 | 누르면 접기 · 펴기 | 새로 | CameraTreeModesAndPermission |
| S4-06 권한 제한 회색 | PLAYBACK 없는 카메라 = 회색 점 · 흐린 글 · 툴팁 "권한: PLAYBACK 필요" · 끌기 · Enter · 두 번 누르기로 놓을 수 없음 | 새로 | CameraTreeModesAndPermission |
| S4-07 놓기 | 끌어 놓기 · 두 번 누르기 · 검색 Enter, 채운 칸 바꾸기 = 10초 되돌리기 토스트 · Ctrl+Z(`S4-key-undo`) | 고침(되돌리기) | ReplaceTileOffersUndo · SearchEnterPlacesCamera · CtrlZUndoesLayoutChange |
| S4-08 전송 7개 | 이전/다음 이벤트(5초 전) · 역재생 · ±프레임 · 재생/정지 · 재생 | 같음(아이콘 고침) | GotoTimeAndEvents · SpeedButtonsAndBadge |
| S4-12 깃발 클릭 | 이벤트 5초 전으로 | 같음(화면 전용 타임라인 flagActivated) | GotoTimeAndEvents |
| S4-13 [길이 설정] | settings.open{page:camera, section:recording, camera} | 새로 | SegmentSettingsAndTimelineRetry |
| S4-14 필터 칩 | 전체 · 모션 · 침입 · 라인 | 새로 | PanelRangeAndFilters |
| S4-14 카드 | 누르기 = 5초 전 + 고른 카드(ac 테두리 · sel), 두 번 = 그 카메라 크게 | 고침(카드) | PanelRangeAndFilters |
| 달력 ‹ › | 이전/다음 달 + 그달 달력 다시 부름 | 같음 | Calendar |

## 3. 요소 대조표
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S4-01 | 분할 | 있음 | 같음 | 24(작게) | 1 · 2×2 · 3×3 · 4×4 · t-sm | 켜짐 acb · ac · act | — | — | 고침 | 28 도구 단추 → 작은 보조 단추 |
| S4-02 | 날짜 · 달력 | 있음 | 같음 | 28 | "2026-10-23 (금)" + 달력 아이콘 | pn · ln2 · tx | 밑줄(lane) 녹화 · 숫자(evt) 이벤트 · 취소선 보존 지남 | ? 달력 안 | 고침 | 아이콘(직접 그림) · 보존 지남 범례 · 비활성 규칙 |
| S4-03 | 현재 시각 | 있음 | 같음 | 28 | 고정폭 17/500 + ms 13 tx3 | tx · tx3 | — | — | 고침 | 한 글꼴 → 두 크기. 캔버스 18px 은 척도에 없어 t-lg 17 |
| S4-04 | 재생 모드 배지 | 있음 | 같음 | 22 칩 | t-xs | tx2 · ln2 / I-frame: evt · wl | 글자 4종 | — | 같음 | |
| S4-05 | 동기 · 줌 · 스냅샷 · 북마크 · 내보내기 | 있음 | 같음(오른쪽 끝) | 24 · 28×28 · 28 | 동기 · 아이콘 3 · 내보내기 | 켜짐 acb / 고스트 tx2 / 주 ac | 비활성 45% + 툴팁 "권한: … 필요" · 서버 준비 중 툴팁 | — | 고침 | 줌 · 스냅샷 새로, 북마크 글자 → 아이콘 |
| S4-06 | 카메라 트리 | 있음 | 같음 | 210~250 · 행 24 | 카메라(t-md) · 지역/그룹/전체 · 이름 t-body | pn · seg bg/ln2 · 점 ok/ac/tx4 · 재생 중 sel | 점 + 이름 · 회색 + 툴팁 | ? 머리 | 고침 | 계층 · 세그먼트 · 권한 회색 새로. 검색 칸은 남김(4절) |
| S4-07 | 재생 타일 | 있음 | 같음 | 2px 틈 · 머리 26 | 이름 t-sm 600 · 배속 t-xs 600 · OSD/코덱 고정폭 t-xs | vov · vtx · vact · vac(고른 칸) | 재생/멈춤 아이콘 + 배속 · 가운데 상태 글 | — | 고침 | ▶/❚❚ 글리프 → 아이콘, 녹화 없는 날 "이 날 녹화 없음" |
| S4-08 | 전송 단추 | 있음 | 같음 | 28×28 · 재생/정지 40×28 주 | 아이콘 16 | pn · ln2 · tx / 주 ac · inv | 재생 ↔ 일시정지 아이콘 + 접근 이름 | — | 고침 | 글리프 → 직접 그린 아이콘 |
| S4-09 | 배속 | 있음 | 같음 | 24 | ◀8× … 32× t-sm | 켜짐 acb · ac · act | — | ? 같은 줄 | 고침 | 13 → 12단계, 두 줄 → 전송 줄과 한 줄 |
| S4-10 | 축척 | 있음 | 전송 줄 끝 + 둘째 줄 왼쪽(줄바꿈) | 24 | 24h 12h 6h 4h 1h 30m 10m 5m 1m | pn · ln2 / 켜짐 acb · ac | — | (S4-11 ?) | 고침 | 9단계. 첫 줄에 남는 개수는 폭 차이(5절) |
| S4-11 | 레인 · 범례 | 있음 | 같음 | 이름 칸 150 · 레인 36 · 눈금 24 | 이름 t-sm + 녹화 모드 부제 t-xs tx4 · 범례 t-xs tx3 | lane · laneev · rec 빗금 · ln3 세로 줄 · ln3 면 · acb 빗금 + ac 테두리 | ⚠ 아이콘 + "장애 공백" · 막대 위 원인 이름 | ? 범례 줄 | 고침 | 화면 전용 타임라인: 빈 구간 원인 6종(forbidden · elsewhere · 녹화 스케줄 · gap_reason) · 범례 7종 · 부제는 평상일 때만 · 겹치는 끝 눈금 글 생략 |
| S4-12 | 재생 위치 · 깃발 | 있음 | 같음 | — | — | rec 선 · 깃발 rec/ev/ac | 머리 모양 ◆ ▲ ● | (S4-11 ?) | 같음 | 공용 타임라인 |
| S4-13 | 세그먼트 정보 · 길이 설정 | 있음 | 범례 줄 오른쪽 | — | 고정폭 t-xs "세그먼트 4초 · GOP 1초 · ARIA-256-GCM" · 링크 | tx3 · ac | — | — | 고침 | 새로(고른 타일 카메라의 recording · 녹화 프로파일) |
| S4-14 | 이벤트 스냅샷 패널 | 있음 | 같음 | 260~310 · 레일 38 · 카드 썸네일 104×58 | "이벤트 스냅샷" t-md + 개수 · 칩 t-xs · 유형 t-xs 600 · 시각 고정폭 | pn · ln · 칩 acb · 카드 고름 ac/sel · 유형 rect/evt/ac | ◆ ▲ ● 아이콘 + 유형 글 | ? 머리 | 고침 | 썸네일 = `GET /events/{id}/snapshot`(가운데 자르기 · 모서리 3), 404 면 자리표시 + "서버 준비 중" 툴팁 · 더 묻지 않음 |

## 4. 화면 상태 대조표
| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 평상 | 카메라 4대 놓고 레인 · 깃발 받음 | 같음(남김 항목 빼고) | 고침 | img/s4-playback/Playback-base-after.png |
| 불러오는 중 | 타임라인 응답 지연 | 같음 — 레인 자리(이름 + 12px 회색 막대) · 재생 위치 · 깃발 숨김 · "타임라인 불러오는 중…" 칩 · 타일 "불러오는 중 · 첫 I-frame 대기" · 패널 "불러오는 중…" | 고침 | Playback-loading-after.png |
| 녹화 없는 날(빈 상태) | 그날 span 없음 | 같음 — 레인 바탕만 · 부제 없음 · 재생 위치 없음 · "10월 11일 녹화 없음 · ‹ 10월 10일 · 10월 12일 ›" · 타일 "이 날 녹화 없음" · "이 날 이벤트 없음" | 고침 | Playback-norec-after.png(이전엔 하루 전체가 "장애 공백" 빗금) |
| 빈 상태(카메라 없음) | 처음 | "카메라를 끌어다 놓으면 고른 날의 0시~24시 타임라인이 열립니다" · 패널 "카메라를 놓으면 그날 이벤트가 보입니다" | 같음 | |
| 오류 | 타임라인 500 | "타임라인을 불러오지 못했습니다 · 원인" + [다시 시도](S4-11-retry) | 고침 | 다시 시도 새로 |
| 권한 없음 | 타임라인 403 · 카메라 권한 | "권한: PLAYBACK 필요" · 트리 회색 · 단추 비활성 + 툴팁 · 타일 "이 카메라의 재생 권한이 없습니다" | 고침 | |
| 서버 준비 중 | 404(타임라인 · 북마크 · 스냅샷 · 지역 · 그룹 · Media 명령) | 해당 요소에 "서버 준비 중 — 엔드포인트" | 같음 | |
| 서버 전환 중 | SessionManager Reconnecting | 타일 "⟳ 서버 전환 중 · 정지 화면" · 북마크 · 스냅샷 · 내보내기 비활성 + 툴팁 · 타임라인 알림 `switching` · 끝나면 타임라인 다시 부르고 그 위치에서 재생 | 고침 | ServerSwitching |
| 저장 실패 | 북마크 · 스냅샷 POST 실패 | 단추 `screenState=save_failed` + 툴팁 원인 · 다시 누르면 다시 시도 · 상태 표시줄 알림(오류는 토스트 금지) | 고침 | |
| 레이아웃 변경 | 채운 칸에 다른 카메라 | 10초 되돌리기 토스트 · Ctrl+Z | 고침 | 공통 규칙 '위험 동작'(S4 에 2차 확인 대상 동작은 없음) |
| 달력 펼침 | `{"cal":true}` | 같음 | 고침 | Playback-calendar-after.png(팝업 위치는 offscreen 찍기 합성 차이) |
| 라이트 테마 | 테마 전환 | 토큰대로 다시 칠함 | 같음 | Playback-light-after.png |

## 5. 남긴 차이와 이유
2차에서 해소: 축척 4h · 5m(9단계) · 빈 구간 원인 6종 무늬와 범례 · 레인 녹화 모드 부제 · 불러오는 중 12px 자리 · 타임라인 위 빈 줄 ·
카드 썸네일 · S · Z · Ctrl+Z 단축키 · 서버 전환 중 화면 표시 · 배속 단추 사이 6 — 모두 화면 폴더 안(PlaybackTimeline · playback_lanes ·
FlowRow · 화면 안 QShortcut)으로 고쳐 공용 부품을 건드리지 않았다.

| 요소 ID | 차이 | 이유 |
|---|---|---|
| S4-10 | 첫 줄 끝에 축척이 3개(24h 12h 6h) 남음 — 캔버스는 24h 하나 | 줄바꿈 배치는 같고(FlowRow = flex-wrap) 남는 폭이 다름 — 공용 MainWindow 도크 띠 때문에 가운데 폭이 캔버스와 다름 |
| S4-11 | 레인 폭이 좁아 끝 눈금 "24:00" 글을 뺌(눈금 선은 있음) | 같은 이유(가운데 폭) — 캔버스는 칸 밖으로 넘쳐 보이지만 위젯은 넘칠 수 없어 겹치는 글을 생략 |
| S4-06 | 검색 칸이 더 있음 | 키보드만으로 놓기(디자인 시스템 10.2 · WCAG 2.5.7) · E2E 시나리오 계약(S4-06-search + Enter) |
| S4-06 · S4-14 | 패널 제목 15px(캔버스 13) | 디자인 시스템 4.2 t-md(패널 제목) · 공용 SectionHeader |
| S4-03 | 시각 17px(캔버스 18) | 글자 척도에 18 없음 — t-lg 17 |
| 전체 | 주 창 왼쪽 · 오른쪽에 빈 도크 띠(약 146px) | 공용 부품 — MainWindow: 재생 작업 공간에서도 dockLeft · dockRight 가 보임 |
| AppBar | "Open NVR" · 리소스 값 "—" | 공용 부품 — AppBar(찍기 시험엔 리소스 자료 없음) |
| S4-05 · 레이아웃 변경 | S · Z · Ctrl+Z 가 키맵(ActionRegistry)이 아니라 화면 안 단축키 | 공용 부품 — ActionRegistry 에 playback.snapshot · playback.zoom · playback.undo 가 생기면 install.cpp 가 그쪽을 쓰고 화면 안 단축키를 끈다 |
| 서버 전환 중 | 공용 S1-17 배너와 함께 보임 | 배너는 공용, 화면은 타일 · 저장 동작 · 타임라인만 맡음 |
| S4-07 | 찍은 그림의 타일 영상 · OSD 가 비어 있음 | 시험 데이터 — 가짜 Media 의 표본 프레임이 offscreen 에서 그려지기 전에 찍음(상태 · 머리 · 코덱은 실제 값) |
| S4-14 | 카드 수 18(캔버스 37) | 시험 데이터 — 찍기 시험의 가짜 이벤트 수 |

## 6. 전후 이미지
- img/s4-playback/Playback-base-before.png(이전 — 찍기 시험에 글꼴을 올리기 전이라 글자가 네모) · Playback-base-after.png(2차 — 원인 무늬 · 부제 · 9단계 축척)
- img/s4-playback/Playback-loading-after.png · Playback-norec-after.png · Playback-calendar-after.png · Playback-light-after.png

## 7. 다룬 SB 흐름 · 시나리오
- SB4 날짜 지정 재생 · 고배속 · 프레임 확인 — apps/nvr-client/e2e/scenarios/s4-sb4-date-highspeed.json(2차: 축척 4h · 5m · 24h 레인 찍기 더함, 돌리지 않음)
- S4 기본 재생 — s4-playback.json(0.25× → 0.5× 로 고침) · 동기 재생 — s4-sync.json(그대로)

## 8. 시험
- `ctest --test-dir build/check -C Release -R Playback` — 51개 통과(핸들러 대조 · 논리 · 엔진 · 화면 · 타임라인 · 화면 상태 · 찍기)
- 2차 새 시험: PlaybackLanes.ScalesAndTicks · SpanKindsFromServer · PlaybackTimelineWidget.LoadingPlayheadClickWheel ·
  PlaybackScreenStates.LanesShowReasonsAndMode · CtrlZUndoesLayoutChange · ServerSwitching · EventThumbnails