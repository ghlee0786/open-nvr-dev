# s6-events — S6 이벤트 검색 · S21 북마크 · 증거 보존 · 열람 요구 대조표

- 와이어프레임: `docs/designs/wireframes/EventSearch.dc.html` · `docs/designs/wireframes/Evidence.dc.html` (DCLogic 핸들러 = 동작 명세)
- 요소 표: 스토리보드 문서 S6-01 … S6-11 · S21-01 … S21-05, canvas.json 메모 `n_s6` · `n_s21`
- 구현: `apps/nvr-client/src/screens/event_search/` (`event_search_page` · `evidence_page` · `events_workspace` · `event_search_widgets` · `event_search_logic`)
- 시험: `apps/nvr-client/tests/screens_event_search/` — `event_search_page_test.cpp`(핸들러 전환 · 단추 클릭) · `event_search_logic_test.cpp` · `event_search_fidelity_test.cpp`(offscreen 1440×900 찍기 + 캔버스 대조 판정)
- 비교 그림: `NVR_FIDELITY_OUT=<폴더>` 로 `S6Fidelity.GrabSearchAndEvidence` 를 돌려 `S6.png` · `S21.png` · `S21-unlock.png` 를 얻고 `scripts/e2e-compare.ps1 -Board EventSearch|Evidence -Client <png>` 로 나란히 본다(`data/e2e/compare/EventSearch.png` · `Evidence.png`). 글꼴이 보이려면 offscreen 에 `QT_QPA_FONTDIR=C:\Windows\Fonts` 가 필요하다.
- E2E 시나리오(헤디드, 돌리지 않음): `apps/nvr-client/e2e/scenarios/s6-event-search.json` · `s21-evidence.json` (SB3 증거 보존 · SB9 열람 요구 흐름의 S6 · S21 컷)
- 요소 ID: objectName = 와이어프레임 ID. 단 `?` 단추는 objectName 이 공용 `helpButton`(원 테두리 QSS 선택자)이어야 하므로 ID 를 `property("elementId")` 에 둔다(`S6-01-help` · `S6-04-help` · `S6-05-help` · `S21-help`).

## 1. 핸들러 대조 — EventSearch.dc.html (S6)

| 와이어프레임 핸들러 | 상태 전환(명세) | 구현 | 상태 | 시험 |
|---|---|---|---|---|
| (처음 상태) | saved night · 7d · tod 켬 · 월~금 | `applyDefaults` — 최근 7일 · 매일 22:00~06:00 · 월~금 · 유형 침입 · 라인 · 모션 · 전체 카메라 | 구현 | ElementIds |
| `search(patch)` (공통) | `{ phase: searching, hour: -1, memo: false }` | `search()` — 막대로 고른 시각(`hour_`)을 풀고 조치 메모 창을 닫은 뒤(응답을 기다리지 않음) 지금 조건으로 찾는다. 막대(`pickHour`) · [다시 시도] · 서버 전환 뒤 재요청은 `retrySearch()` 로 같은 조건(고른 시각 포함)을 다시 보낸다 | 구현 | RunSearchClearsHourAndMemo |
| `sv.pick` (저장한 필터 칩) | saved 바꾸고 바로 검색 | `GET /api/v1/me/layout` 의 `saved_filters` → 칩(`S6-01-<id>`, 공유 필터는 툴팁) → `pickSaved` = `applySaved` + `search()`. 손으로 조건을 바꾸면 칩이 풀림. 칸이 없으면 `S6-01-state` 서버 준비 중, 빈 배열이면 "저장한 필터가 없습니다" | 구현 | SavedFilterChipSearches · SavedFiltersEmpty · SavedFiltersFromLayout |
| `pd.pick` (기간 칩) | period 만 바꿈(검색은 안 함) | `setPeriod` — 시작 · 끝 칸을 채우고 [검색] 강조(dirty). 칩 폭 = 글 + 좌우 8(`fitChip`) | 구현 | SearchSendsFilterAndFillsTable |
| `toggleTod` | tod 켜고 끔 → 시각대 줄 · 분포 흐림 | `S6-03-toggle` → 시각대 줄 표시/숨김, `+1일` 칩, 분포 막대 포함/제외 다시 칠함 | 구현 | TimeOfDayAndWeekday |
| `dw.pick` (요일) | dow[i] 토글 | `S6-03-dow-n` → `dow=1-4,7` 인자 + 받은 뒤 다시 거름 | 구현 | TimeOfDayAndWeekday · DowParamAndFacetsPath · DowMaskFromParam |
| (트리) 카메라 체크 | — | `S6-04-list` 지역 트리(`GET /regions` + 카메라 `region_id`): 하위 일부 = "일부", 전부 = 카메라 수, 카메라 없는 지역은 뺌. 펴기 = 일부만 고른 지역(아무것도 안 골랐으면 하위 지역이 있는 지역), 높이 = 보이는 줄 수 | 구현 | RegionTreeMarksPartial |
| `br.pick` (분포 막대) | hour 토글(같은 막대 = 해제), memo 닫기 | `pickHour` — 그 한 시간을 `tod_from/tod_to` 로 다시 찾고 분포는 유지, 결과 머리 칩 `HH시만 ✕`, 건수 = 그 시각 facets, 막대 테두리 + 말풍선 | 구현 | HourBarPickAndClear |
| `clearHour` (칩 ✕) | hour = -1 | `S6-08-hour` 클릭 → 전체 조건(facets 포함)으로 다시 | 구현 | HourBarPickAndClear |
| `viewThumb` · `viewList` | view 전환 | 세그먼트 `S6-08-thumbs` · `S6-08-list` → 카드 · 표가 같은 모델 · 선택 공유 | 구현 | ViewToggleKeepsSelection |
| `runSearch` | search() | [검색] · Enter(필터 어디서든) = `search()`. 검색 중 = 진행 카드 + 자리표시 카드 8장, 결과 머리 `— 건` | 구현 | RunSearchClearsHourAndMemo(단추 클릭) · EnterSearches · CancelDropsLateResponse |
| `cancelSearch` | phase done(그대로) | 세대 번호로 늦은 응답 버림, 보던 보기로 | 구현 | CancelDropsLateResponse |
| `widenMonth` | search({ period: month }) | 0건 카드 [이번 달로 넓히기](주 버튼) → `setPeriod(ThisMonth)` + `search()`(시각 거름도 풀림) | 구현 | EmptyThenWidenToMonth(단추 클릭) · RunSearchClearsHourAndMemo |
| `resetFilter` | search({ saved: night, period: 7d, tod: true }) | 0건 카드 [필터 초기화](`S6-08-reset`) → 처음 조건 위에 첫 저장한 필터(캔버스 night)를 채우고 그 칩을 고른 뒤 `search()`. 저장한 필터가 없으면 처음 조건만 | 구현 | SavedFilterChipSearches · EmptyResetFilterSearchesAgain · OpenSearchFillsConditions |
| `r.pick` (카드/행) | sel 바꾸고 memo 닫기 | 선택 바뀌면 상세 갱신 · 메모 창 닫힘 · 스냅샷 요청 | 구현 | ViewToggleKeepsSelection(카드 클릭) · RunSearchClearsHourAndMemo · MemoClosesOnOtherSelection |
| `startAck` | 알람 연결이면 memo 열기, 아니면 바로 acked | 정보 이벤트 = `POST /events/{id}/ack`, 알람 연결 = 조치 메모 창. 카메라에 EVENT 가 없으면 미리 비활성 + "권한: EVENT 필요" | 구현 | AcknowledgeInfoAndAlarmEvent · CameraPermissionsDisableBeforeClick |
| `confirmAck` | acked + memo 닫기 | `POST /alarms/{id}/resolve {memo}` → 확인됨, 실패면 메모 유지 + 알림 | 구현 | AcknowledgeInfoAndAlarmEvent |
| `closeMemo` | memo 닫기 | `S6-11-memo-cancel` | 구현 | MemoClosesOnOtherSelection |
| (알람 칸) | 알람 링크 | 알람 번호 = 링크 → `alarm.open`, 뒤 글 = 처리 담당 | 구현 | AlarmHandlerText · IntentsFromSelection |
| (버튼) CSV | — | `GET /events?…&limit=100000&format=csv` → 저장 + 알림, 404 면 서버 준비 중 비활성, 고른 카메라 모두 EVENT 없으면 비활성 + 툴팁 | 구현 | CsvExportSavesFile · CameraPermissionsDisableBeforeClick |
| (링크) 이 시점 재생 · 내보내기 · 북마크 | 다른 화면 | `playback.open`(PLAYBACK) · `export.open`(EXPORT, 여러 개면 모두 있어야) · `bookmark.add`(BOOKMARK, 아이콘 + B 키) — 권한 비트 없으면 비활성 + 툴팁, 키 · 메뉴로도 나가지 않음 | 구현 | IntentsFromSelection · BookmarkIconAndKey · CameraPermissionsDisableBeforeClick |
| `setTheme` | 테마 | 공용 AppBar | 공용 | — |

## 2. 핸들러 대조 — Evidence.dc.html (S21)

| 와이어프레임 핸들러 | 상태 전환(명세) | 구현 | 상태 | 시험 |
|---|---|---|---|---|
| `f.pick` (거름 칩 6개) | filter 바꿈 | 전체 · ■ 잠금 · □ 북마크만 · ▲ 기한 임박 · ◆ 열람 요구 · 기한 지남, 0건이면 "해당하는 항목이 없습니다" | 구현 | EvidenceHandlers · BookmarksAndFilters |
| `r.pick` (행) | sel 바꾸고 unlock 닫기 | 줄 클릭 → 상세 갱신(확인 창은 모달이라 선택이 바뀌기 전에 닫힘) | 구현 | EvidencePendingThenList(줄 클릭) · EvidenceExtendLock |
| `openIntake` · `closeIntake` | 접수 칸 열고 닫기 | `showIntake`(이미 열려 있으면 적은 것을 지우지 않음) · [취소] = 닫기(버리기) · [접수] = `POST /subject-requests`(기한 = 접수일 + 10일) — 성공한 뒤에만 닫고 비움, 실패면 칸 · 입력 유지 + "… · 다시 시도", 보내는 중 [접수] 비활성 | 구현 | EvidenceHandlers(접수 실패 → 유지 → 다시 시도 성공) |
| `askUnlock` | 확인 칸 열기(막는 것이 없을 때만) | [잠금 해제](`b d` 위험 단추 모양: bb 바탕 · bl 테두리 · rect 글자) → `DangerConfirm`(영향 `unlockEffect` · 사유 필수 · 대상 이름 · 비밀번호 재확인, 기본 버튼 = 취소) | 구현(확인은 모달 — 공용 위험 동작 규칙) | EvidencePendingThenList(단추 클릭 · 모양) · EvidenceCellsAndUnlockEffect |
| `cancelUnlock` | 확인 칸 닫기 | DangerConfirm [취소] · Esc → 아무것도 보내지 않고 닫힘 | 구현 | EvidencePendingThenList |
| `doUnlock` | lockMap[id] = false | `POST /bookmarks/{id}/unlock {reason, password}` → 다시 받기 | 구현 | EvidencePendingThenList |
| `lockNow` | lockMap[id] = true | `POST /bookmarks/{id}/lock {lock_until_us}`(6개월), BOOKMARK 없으면 미리 비활성 | 구현 | EvidenceHandlers · CameraPermissionsDisableBeforeClick |
| (버튼) 기한 연장 | — | `extendCurrent` — `lock_until_us = 기한 + 6개월`, BOOKMARK 없으면 미리 비활성 | 구현 | EvidenceExtendLock |
| (단계) 제공 · 종결 | 결재 뒤에만 | `request_step = provide` + request.manage 일 때만 → `POST /exports/{id}/close` | 구현 | EvidenceHandlers · EvidencePermissionsDisableWithTooltip |
| (링크) 재생 · 내보내기 · 가림 내보내기 상태 | 다른 화면 | `playback.open`(PLAYBACK) · `export.open`(EXPORT, 가림은 request 인자) | 구현 | CameraPermissionsDisableBeforeClick |
| (칸) 메모 | 고쳐 쓰기 | 고친 뒤 800ms 또는 다른 항목으로 옮기면 `PUT /bookmarks/{id} {memo}`, "저장됨 HH:mm", 실패면 다시 보낼 수 있게 남김, 404 면 읽기 전용 | 구현 | EvidenceMemoSaves |

## 3. 요소 대조 — S6

| ID | 요소 | 와이어프레임 | 구현(전 → 후) | 상태 |
|---|---|---|---|---|
| S6-01 | 저장한 필터 | "저장한 필터" · 칩 3개 · ? | (맨 앞 탭 세그먼트) · "저장한 필터" · 칩 · ?(원 모양 — 전: objectName 을 바꿔 원이 빠짐) | 차이(의도) — 아래 7절 |
| S6-02 | 기간 | 칩 4+1(flex-wrap), 시작 ~ 끝 한 줄 | 칩 폭을 글에 맞춤(전: Qt 도구 버튼 여백으로 3+2) → 4+1 | 맞춤 |
| S6-03 | 시각대 · 요일 | 토글 칩 + ? · 22:00 ~ 06:00 · +1일 · 요일 7칩 | 같음 | 맞춤 |
| S6-04 | 카메라 | 본관동(일부) › 정문 · 주차장 · 별관동, 바로 아래 간격 16 · 유형 | 일부만 고른 지역만 폄 · 꺾쇠 없음(전: 지역 줄에 꺾쇠) · 높이 = 보이는 줄 수(전: 5줄 고정 → 빈 띠 약 60px) · ?(원) | 맞춤 |
| S6-05 | 유형 | 6줄 · 체크 · 심각도 기호 · 이름 · 건수 | 같음 · ?(원) | 맞춤 |
| S6-06 | 확인 상태 · 검색 · 필터 저장 | 콤보 · [검색] · [필터 저장] | 같음([필터 저장]은 비활성 + 툴팁 — 7절) | 차이(공용 경로) |
| S6-07 | 시각대별 분포 | 24 막대 · 범례 · ? | 같음 | 맞춤 |
| S6-08 | 결과 머리 · 검색 중 | 건수 · 소요 · 시각 칩 · 권한 밖 · 썸네일/목록 · CSV · ? | 같음 | 맞춤 |
| S6-09 | 결과 카드 | 4열, 카메라 "이름 · 지상 A" | 카메라 "주차 BulletCam7 · 지상 A구역"(깊은 지역의 끝 이름) · 3열 | 차이(열 수 — 7절) |
| S6-10 | 선택 상세 | 카메라 "주차 BulletCam7 · 주차장 › 지상 A구역" | 같음(비교 그림 가짜 데이터에 2단계 지역을 넣어 확인) | 맞춤 |
| S6-11 | 조치 · 조치 메모 | [이 시점 재생] [확인] [내보내기] 북마크 | 같음 + 권한 비트로 미리 비활성 · 툴팁 | 맞춤 |

## 4. 요소 대조 — S21

| ID | 요소 | 와이어프레임 | 구현(전 → 후) | 상태 |
|---|---|---|---|---|
| 머리 | 세그먼트 · ? · 잠긴 구간 412 GB · 볼륨 1.1% · [열람 요구 접수] | 세그먼트 바로 뒤 ?(원 — 전: 원이 빠짐) · 합계 · [열람 요구 접수] | 맞춤 |
| S21-01 | 목록 | 6열 · 모든 칸 위 줄 맞춤 · 고른 줄 왼쪽 3px ac · 크기 mono | 모든 칸이 `EvidenceCellDelegate`(위 줄 같음, 전: 상태 · 기한 · 사건 칸이 7px 위, 크기 칸은 세로 가운데) · 0번 칸 delegate 가 고른 줄 막대 3px(전: 공용 막대가 덮여 없음) · 크기 오른쪽 mono · "주차 BulletCam7 외 2" | 맞춤 |
| S21-02 | 상세 | 폭 340 · 구간 · 카메라 전부 · … · 버튼 | 폭 380 → 340 · 카메라 "로비 DomeCam1 · 로비 DomeCam2" | 맞춤 |
| S21-03 | 잠금 효과 | ? 도움말 | 머리 ? 도움말 | 맞춤 |
| S21-04 | 잠금 해제 | [잠금 해제] `b d` + ? · 막힘 문구 · 칸 안 확인 | `b d` 모양(전: 보조 버튼) · 막힘 문구 · DangerConfirm 모달 | 맞춤(확인은 모달 — 7절) |
| S21-05 | 열람 요구 | 단계 알약 6: 윗줄 접수 › 구간 찾기 › 잠금, 아랫줄 가림 내보내기 › ● 결재 › 제공 · 종결 | 알약 좌우 여백 8(contentsMargins — 전: QSS padding 이 크기에 늦게 들어가 글이 테두리에 붙고 '제공 · 종결' 만 다음 줄) → 캔버스와 같은 줄 바꿈 | 맞춤 |

## 5. 화면 상태 6종

| 상태 | S6 | S21 |
|---|---|---|
| 불러오는 중 | 진행 카드 + 자리표시 카드 8장, 스냅샷 · 저장한 필터 각각 | 목록 전체 불러오는 중 |
| 빈 상태 | 0건 = 원인 + [이번 달로 넓히기] + [필터 초기화] | "북마크가 없습니다" / 거름 0건 = 표 아래 안내 |
| 오류 | 직전 결과 흐리게 + 띠 "검색하지 못했습니다 · 다시 시도"(같은 조건 다시) | 오류 카드 + 다시 시도 |
| 권한 없음 | 403 → 권한 없음(EVENT). 버튼은 카메라 권한 비트(`effective_perms`)로 미리 비활성 + "권한: … 필요" | 403 → 권한 없음(BOOKMARK). 전역(storage.manage · request.manage) · 카메라 비트(BOOKMARK · PLAYBACK · EXPORT)로 미리 비활성 + 툴팁 |
| 서버 전환 중 | 503 · offline → 띠 "서버 전환 중 — 전환되면 다시 검색합니다", `sessionRestored` 에 같은 조건으로 다시 | 세션 Reconnecting · 503 not_active · offline → 변경(잠금 · 연장 · 해제 · 접수 · 제공 · 메모) 잠김 + 툴팁 "서버 전환 중 — 전환되면 다시 보냅니다", 실패한 요청은 모아 두었다가 `sessionRestored`(또는 다음 목록 받기 성공) 뒤 다시 보냄. 목록 받기 실패면 띠 "서버 전환 중 — 전환되면 다시 받습니다" |
| 저장 실패 | 확인 기록 실패 → 메모 유지 + "… · 다시 시도" | 접수 실패 → 칸 · 입력 유지(다시 [접수] = 다시 시도, [취소] = 버리기), 잠금 · 해제 실패 → "… · 다시 시도", 메모는 다시 보낼 수 있게 남김 |
| 서버 준비 중(추가) | 저장한 필터 · 필터 저장 · CSV · facets · 스냅샷 — 그 구역만 | GET /bookmarks 404 → 화면 전체, 접수 비활성, 메모 PUT 404 → 읽기 전용 |

## 6. 비교 그림(2026-10-26, 2회차)

- 만드는 법: `NVR_FIDELITY_OUT=<폴더> QT_QPA_FONTDIR=C:\Windows\Fonts ctest -R S6Fidelity` → `scripts/e2e-compare.ps1 -Board EventSearch -Client <폴더>\S6.png` · `-Board Evidence -Client <폴더>\S21.png`.
- 가짜 데이터: 캔버스 결과 12건 · facets · 지역 2단계(본관 › 정문 · 로비, 주차장 › 지상 A구역 · 지하 B1, 별관 · 외곽) · 카메라 10대 · 저장한 필터 3개(`night`) · 북마크 6건(여러 카메라 3 · 2 · 2대, 기한은 오늘 기준이라 D-6 · D-1, 로비 분실물 선택).
- 시험이 판정하는 것(찍기만 하지 않음): 기간 칩 4+1 · `?` 단추 모두 helpButton 원(지름 18) · 트리 높이 = 5줄 · 트리 다음 간격 16 · 카드/상세 카메라 지역 경로 · S21 "외 n" · 상세 카메라 전부 · 단계 알약 줄 바꿈 · 알약 여백 · 고른 줄 막대 픽셀 = ac · 제목/상태/크기 칸의 첫 글 줄 높이 차 ≤ 3px · [잠금 해제] 바탕 픽셀 = bb.
- 이번 회차에 고친 것: `?` 원 모양, 고른 줄 막대, 칸 위 줄 맞춤, 단계 알약, [잠금 해제] 위험 단추 모양, 상세 폭 340, 기간 칩 4+1, 트리 빈 띠 · 꺾쇠, search() 의 hour · memo 전환, resetFilter 의 첫 저장한 필터, 접수 실패 시 입력 유지, 권한 미리 비활성, S21 서버 전환 중.

## 7. 남은 차이

- S6-01 탭 세그먼트: S6 캔버스의 저장한 필터 줄에는 [이벤트 검색 | 북마크 · 증거 보존] 이 없지만 S21 캔버스에는 같은 줄 맨 앞에 있고 스토리보드는 S21 = "S6 옆 탭"이다. S6 에서 빼면 S21 로 가는 길이 B 키 의도뿐이라 두 탭 모두 같은 자리(맨 앞)에 둔다 — 의도한 차이. 캔버스 S6 쪽에 세그먼트를 그려 넣는 것은 디자인 몫.
- S6-09 카드 4열 → 3열: 공용 주 창의 왼쪽 · 오른쪽 접힌 도크 띠(각 약 70px)만큼 가운데가 좁아 180 최소 폭 카드가 4장 들어가지 않는다 — 공용 MainWindow 몫.
- S6-06 [필터 저장]: 저장은 `PUT /me/layout`(If-Match) 인데 그 문서는 공용 LayoutSync · LayoutModel 이 들고 있어 화면이 따로 PUT 하면 판 번호가 엇갈리고 LayoutModel 이 모르는 `saved_filters` 가 다음 저장에서 지워질 수 있다 — 공용 LayoutModel 에 `saved_filters` 칸 + 저장 API 가 생길 때까지 비활성 + 툴팁.
- S21-04 확인: 와이어프레임은 상세 안 칸(alertdialog, 그만두기 · 해제), 구현은 공용 위험 동작 규칙(디자인 시스템: 위험 동작은 모달 + 대상 이름 입력)에 따라 DangerConfirm 모달.
- S21-01 "로비 DomeCam1·2": 캔버스는 같은 접두어를 줄인 표기, 구현은 일반 규칙 "첫 카메라 외 n"(로비 DomeCam1 외 1).
- 창 틀: 주 창 도크 띠 · AppBar 모양 · 창 최소 너비는 공용 MainWindow · AppBar 몫.
- 체크 상자 표시자: 공용 QSS 에 모양이 없어 이 화면 QSS 로 칠했다(체크 글리프 없이 채움) — 공용 요청.
- 북마크 아이콘: 공용 아이콘 묶음에 `bookmark-simple` 이 없어 화면 안에서 같은 격자로 그렸다 — 공용 요청.
- 공용 DataTable 의 고른 줄 막대는 2px(와이어프레임 3px) — S21 은 화면 delegate 가 3px 로 그리지만 S6 목록 보기는 공용 막대 그대로. 공용 요청.
