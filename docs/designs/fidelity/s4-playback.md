# S4 재생 — 대조 기록

## 1. 기준
- 보드: Playback.dc.html(S4 재생) · 캔버스 1440×900 · 배율 1(클라이언트 PNG 96 dpi)
- 문서: 설계 문서 "S4 재생" 요소 표(S4-01 ~ S4-14) · 공통 규칙(권한 · 화면 상태 · 위험 동작) · 디자인 시스템 3(의미 색 · 모양) ·
  4(글자) · 5(크기) · 7(아이콘 — 글리프 금지) · 11절(버튼 3종 · 배지 · 토스트)
- 클라이언트: 브랜치 cs/s4-playback(기준 client-batch e27a3c7)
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
| scales[k].pick | S4-10 축척 | scale = k → 눈금 · 구간 | 공용 타임라인의 배율 단추를 S4-10 줄로 옮김(`S4-10-<k>`) · + − · 휠 | 고침(4h · 5m 남김) | SpeedAndScalePick |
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
| S4-05 디지털 줌(Z) | 고른 타일 1 → 2 → 4 → 1(가운데 확대, 타일 "줌 n×" 칩) | 새로 | ZoomAndSnapshot |
| S4-05 스냅샷(S) | `POST /snapshots/save` 허가 뒤 워터마크 넣어 PNG 저장 · 404 = 서버 준비 중 · EXPORT 없으면 비활성 | 새로 | ZoomAndSnapshot · PermissionDisabledWithTooltip |
| S4-05 북마크(B) | `POST /bookmarks` · 404 = 서버 준비 중 · 실패 = `save_failed` + 다시 누르면 다시 시도 · BOOKMARK 없으면 비활성 | 고침 | Bookmarks · PermissionDisabledWithTooltip |
| S4-05 내보내기(X) | export.open(고른 구간 또는 보이는 구간) · EXPORT 없으면 비활성 | 고침 | ExportIntent · PermissionDisabledWithTooltip |
| S4-06 지역/그룹/전체 | 서버 지역 · 그룹 계층(공용 tree_model), 없으면 그 단추 비활성 + "서버 준비 중" | 새로 | CameraTreeModesAndPermission |
| S4-06 폴더 | 누르면 접기 · 펴기 | 새로 | CameraTreeModesAndPermission |
| S4-06 권한 제한 회색 | PLAYBACK 없는 카메라 = 회색 점 · 흐린 글 · 툴팁 "권한: PLAYBACK 필요" · 끌기 · Enter · 두 번 누르기로 놓을 수 없음 | 새로 | CameraTreeModesAndPermission |
| S4-07 놓기 | 끌어 놓기 · 두 번 누르기 · 검색 Enter, 채운 칸 바꾸기 = 10초 되돌리기 토스트 | 고침(되돌리기) | ReplaceTileOffersUndo · SearchEnterPlacesCamera |
| S4-08 전송 7개 | 이전/다음 이벤트(5초 전) · 역재생 · ±프레임 · 재생/정지 · 재생 | 같음(아이콘 고침) | GotoTimeAndEvents · SpeedButtonsAndBadge |
| S4-12 깃발 클릭 | 이벤트 5초 전으로 | 같음(공용 타임라인) | (공용 timeline 시험) |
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
| S4-10 | 축척 | 있음 | 둘째 줄 왼쪽 | 24 | 24h 12h 6h 1h 30m 10m 1m | pn · ln2 / 켜짐 acb · ac | — | (S4-11 ?) | 남김 | 4h · 5m 없음(4절). 캔버스는 24h 만 첫 줄 끝 — 줄바꿈 자리 차이 |
| S4-11 | 레인 · 범례 | 있음 | 같음 | 레인 36 | 범례 t-xs tx3 | lane · laneev · rec 빗금 · rs | ⚠ 아이콘 + "장애 공백" | ? 범례 줄 | 남김 | 범례 4종(연속 · 이벤트 · 장애 공백 · 없음). 스케줄 외 · 권한 밖 · 다른 노드 무늬 · 레인 아래 모드 글 없음(4절) |
| S4-12 | 재생 위치 · 깃발 | 있음 | 같음 | — | — | rec 선 · 깃발 rec/ev/ac | 머리 모양 ◆ ▲ ● | (S4-11 ?) | 같음 | 공용 타임라인 |
| S4-13 | 세그먼트 정보 · 길이 설정 | 있음 | 범례 줄 오른쪽 | — | 고정폭 t-xs "세그먼트 4초 · GOP 1초 · ARIA-256-GCM" · 링크 | tx3 · ac | — | — | 고침 | 새로(고른 타일 카메라의 recording · 녹화 프로파일) |
| S4-14 | 이벤트 스냅샷 패널 | 있음 | 같음 | 260~310 · 레일 38 · 카드 썸네일 104×58 | "이벤트 스냅샷" t-md + 개수 · 칩 t-xs · 유형 t-xs 600 · 시각 고정폭 | pn · ln · 칩 acb · 카드 고름 ac/sel · 유형 rect/evt/ac | ◆ ▲ ● 아이콘 + 유형 글 | ? 머리 | 고침 | 제목 · 칩 · 카드 · 레일 아이콘. 썸네일은 자리표시(4절) |

## 4. 화면 상태 대조표
| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 평상 | 카메라 4대 놓고 레인 · 깃발 받음 | 같음(남김 항목 빼고) | 고침 | img/s4-playback/Playback-base-after.png |
| 불러오는 중 | 타임라인 응답 지연 | 같음 — 레인 자리(이름 + 바탕) · "타임라인 불러오는 중…" 칩 · 타일 "불러오는 중 · 첫 I-frame 대기" · 패널 "불러오는 중…" | 고침 | Playback-loading-after.png. 캔버스의 12px 회색 막대 대신 4px 바탕(공용 타임라인) |
| 녹화 없는 날(빈 상태) | 그날 span 없음 | 같음 — 레인 바탕만 · 재생 위치 없음 · "10월 11일 녹화 없음 · ‹ 10월 10일 · 10월 12일 ›" · 타일 "이 날 녹화 없음" · "이 날 이벤트 없음" | 고침 | Playback-norec-after.png(이전엔 하루 전체가 "장애 공백" 빗금) |
| 빈 상태(카메라 없음) | 처음 | "카메라를 끌어다 놓으면 고른 날의 0시~24시 타임라인이 열립니다" · 패널 "카메라를 놓으면 그날 이벤트가 보입니다" | 같음 | |
| 오류 | 타임라인 500 | "타임라인을 불러오지 못했습니다 · 원인" + [다시 시도](S4-11-retry) | 고침 | 다시 시도 새로 |
| 권한 없음 | 타임라인 403 · 카메라 권한 | "권한: PLAYBACK 필요" · 트리 회색 · 단추 비활성 + 툴팁 · 타일 "이 카메라의 재생 권한이 없습니다" | 고침 | |
| 서버 준비 중 | 404(타임라인 · 북마크 · 스냅샷 · 지역 · 그룹 · Media 명령) | 해당 요소에 "서버 준비 중 — 엔드포인트" | 같음 | |
| 서버 전환 중 | — | 공용 S1-17 배너 · Media 끊김 = 타일 오류 "재생을 누르면 다시 엽니다" | 남김 | 화면 고유 표시 없음(4절) |
| 저장 실패 | 북마크 · 스냅샷 POST 실패 | 단추 `screenState=save_failed` + 툴팁 원인 · 다시 누르면 다시 시도 · 상태 표시줄 알림(오류는 토스트 금지) | 고침 | |
| 레이아웃 변경 | 채운 칸에 다른 카메라 | 10초 되돌리기 토스트 | 고침 | 공통 규칙 '위험 동작'(S4 에 2차 확인 대상 동작은 없음) |
| 달력 펼침 | `{"cal":true}` | 같음 | 고침 | Playback-calendar-after.png(팝업 위치는 offscreen 찍기 합성 차이) |
| 라이트 테마 | 테마 전환 | 토큰대로 다시 칠함 | 같음 | Playback-light-after.png |

## 5. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| S4-10 | 축척 4h · 5m 없음(7단계) | 공용 부품 — timeline/timeline_model `Scale` 에 H4 · M5 없음 |
| S4-11 | 스케줄 외 · 권한 밖 · 다른 노드 무늬 없음 — 모든 빈 구간이 "장애 공백"(rec 빗금)으로 그려짐, 범례도 4종 | 공용 부품 — timeline `SpanKind` 가 Continuous · Event · Gap 뿐, recording_index 가 `forbidden` · `elsewhere` · `gap_reason` 을 읽지 않음 |
| S4-11 | 레인 이름 아래 녹화 모드("연속" · "스케줄 07:00~") 없음 | 공용 부품 — `Lane` 에 부제 칸 없음 |
| S4-11 | 불러오는 중 막대가 12px 회색이 아니라 4px 바탕 | 공용 부품 — 타임라인에 자리표시 모양 없음 |
| S4-11 | 타임라인 위 8px 빈 줄 | 공용 부품 — 배율 단추를 S4-10 으로 옮긴 뒤 TimelineWidget 의 단추 줄 여백이 남음 |
| S4-14 | 카드 썸네일이 자리표시(카메라 아이콘) | 공용 부품 — RestClient 가 JSON 만 받음(`GET /events/{id}/snapshot` JPEG 를 못 받음) |
| S4-06 | 검색 칸이 더 있음 | 키보드만으로 놓기(디자인 시스템 10.2 · WCAG 2.5.7) · E2E 시나리오 계약(S4-06-search + Enter) |
| S4-06 · S4-14 | 패널 제목 15px(캔버스 13) | 디자인 시스템 4.2 t-md(패널 제목) · 공용 SectionHeader |
| S4-03 | 시각 17px(캔버스 18) | 글자 척도에 18 없음 — t-lg 17 |
| S4-09 | 배속 단추 사이 4(캔버스 6) | 공용 MainWindow 도크 띠(아래 줄)가 남는 1440 폭에서 한 줄에 들게 |
| 전체 | 주 창 왼쪽 · 오른쪽에 빈 도크 띠(약 146px) | 공용 부품 — MainWindow: 재생 작업 공간에서도 dockLeft · dockRight 가 보임 |
| AppBar | "Open NVR" · 리소스 값 "—" | 공용 부품 — AppBar(찍기 시험엔 리소스 자료 없음) |
| S4-05 | S · Z 단축키가 아직 동작하지 않음(단추 · 메뉴는 됨) | 공용 부품 — ActionRegistry 에 playback.snapshot(S) · playback.zoom(Z) 없음(install.cpp 는 생기면 바로 붙음) |
| 레이아웃 변경 | Ctrl+Z 되돌리기 없음(토스트 [되돌리기] 만) | 공용 부품 — ActionRegistry 에 재생 범위 되돌리기 동작 없음 |
| 서버 전환 중 | 화면 고유 표시 없음 | 공용 S1-17 배너가 맡음 |
| S4-07 | 찍은 그림의 타일 영상 · OSD 가 비어 있음 | 시험 데이터 — 가짜 Media 의 표본 프레임이 offscreen 에서 그려지기 전에 찍음(상태 · 머리 · 코덱은 실제 값) |

## 6. 전후 이미지
- img/s4-playback/Playback-base-before.png(이전 — 찍기 시험에 글꼴을 올리기 전이라 글자가 네모) · Playback-base-after.png
- img/s4-playback/Playback-loading-after.png · Playback-norec-after.png · Playback-calendar-after.png · Playback-light-after.png

## 7. 다룬 SB 흐름 · 시나리오
- SB4 날짜 지정 재생 · 고배속 · 프레임 확인 — apps/nvr-client/e2e/scenarios/s4-sb4-date-highspeed.json(새로, 돌리지 않음)
- S4 기본 재생 — s4-playback.json(0.25× → 0.5× 로 고침) · 동기 재생 — s4-sync.json(그대로)
