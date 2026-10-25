# s6-events — S6 이벤트 검색 · S21 북마크 · 증거 보존 · 열람 요구 대조표

- 와이어프레임: `docs/designs/wireframes/EventSearch.dc.html` · `docs/designs/wireframes/Evidence.dc.html` (DCLogic 핸들러 = 동작 명세)
- 요소 표: 스토리보드 문서 S6-01 … S6-11 · S21-01 … S21-05, canvas.json 메모 `n_s6` · `n_s21`
- 구현: `apps/nvr-client/src/screens/event_search/` (`event_search_page` · `evidence_page` · `events_workspace` · `event_search_widgets` · `event_search_logic`)
- 시험: `apps/nvr-client/tests/screens_event_search/` — `event_search_page_test.cpp`(핸들러 전환) · `event_search_logic_test.cpp` · `event_search_fidelity_test.cpp`(offscreen 1440×900 찍기)
- 비교 그림: `NVR_FIDELITY_OUT=<폴더>` 로 `S6Fidelity.GrabSearchAndEvidence` 를 돌려 `S6.png` · `S21.png` 를 얻고 `scripts/e2e-compare.ps1 -Board S6|S21 -Client <png>` 로 나란히 본다. 글꼴이 보이려면 offscreen 에 `QT_QPA_FONTDIR=C:\Windows\Fonts` 가 필요하다.
- E2E 시나리오(헤디드, 돌리지 않음): `apps/nvr-client/e2e/scenarios/s6-event-search.json` · `s21-evidence.json` (SB3 증거 보존 · SB9 열람 요구 흐름의 S6 · S21 컷)

## 1. 핸들러 대조 — EventSearch.dc.html (S6)

| 와이어프레임 핸들러 | 상태 전환(명세) | 구현 | 상태 | 시험 |
|---|---|---|---|---|
| (처음 상태) | saved night · 7d · tod 켬 · 월~금 | `applyDefaults` — 최근 7일 · 매일 22:00~06:00 · 월~금 · 유형 침입 · 라인 · 모션 · 전체 카메라 | 구현 | ElementIds |
| `sv.pick` (저장한 필터 칩) | saved 바꾸고 바로 검색 | `GET /api/v1/me/layout` 의 `saved_filters` → 칩(`S6-01-<id>`, 공유 필터는 툴팁) → `pickSaved` 가 기간 · 시각대 · 요일 · 카메라 · 유형 · 확인 상태를 채우고 바로 검색. 손으로 조건을 바꾸거나 초기화하면 칩이 풀림. 칸이 없으면 `S6-01-state` 서버 준비 중, 빈 배열이면 "저장한 필터가 없습니다". [필터 저장]은 레이아웃 동기화(PUT · If-Match) 경로가 없어 비활성 + 툴팁 | 구현(저장은 준비 중) | SavedFilterChipSearches · SavedFiltersEmpty · SavedFiltersFromLayout |
| `pd.pick` (기간 칩) | period 만 바꿈(검색은 안 함) | `setPeriod` — 시작 · 끝 칸을 채우고 [검색] 강조(dirty). 칩은 흐름 배치(넘치면 다음 줄) | 구현 | SearchSendsFilterAndFillsTable |
| `toggleTod` | tod 켜고 끔 → 시각대 줄 · 분포 흐림 | `S6-03-toggle` → 시각대 줄 표시/숨김, `+1일` 칩, 분포 막대 포함/제외 다시 칠함 | 구현 | TimeOfDayAndWeekday |
| `dw.pick` (요일) | dow[i] 토글 | `S6-03-dow-n` → `dow=1-4,7` 인자 + 받은 뒤 다시 거름 | 구현 | TimeOfDayAndWeekday · DowParamAndFacetsPath · DowMaskFromParam |
| (트리) 카메라 체크 | — | `S6-04-list` 지역 트리(`GET /regions` + 카메라 `region_id`): 하위 일부 = "일부", 전부 = 카메라 수, 카메라 없는 지역은 뺌, 지역이 없으면 평면 목록. 머리 "n / m대" | 구현 | RegionTreeMarksPartial |
| `br.pick` (분포 막대) | hour 토글(같은 막대 = 해제), memo 닫기 | `pickHour` — 그 한 시간을 `tod_from/tod_to` 로 다시 찾고 분포는 유지, 결과 머리 칩 `HH시만 ✕`, 건수 = 그 시각 facets, 막대 테두리 + 말풍선 | 구현 | HourBarPickAndClear |
| `clearHour` (칩 ✕) | hour = -1 | `S6-08-hour` 클릭 → 전체 조건(facets 포함)으로 다시 | 구현 | HourBarPickAndClear |
| `viewThumb` · `viewList` | view 전환 | 세그먼트 `S6-08-thumbs` · `S6-08-list` → 카드(`S6-09-cards`) · 표(`S6-09-list`)가 같은 모델 · 선택 공유, `S6-09.view` | 구현 | ViewToggleKeepsSelection |
| `runSearch` | phase searching → done | `search()` — 검색 중 = 진행 카드(`S6-08-searching`: 스피너 · "검색 중…" · "n대 · 기간 합계" · [취소] · Esc) + 자리표시 카드 8장(`S6-08-skeletons`), 결과 머리 `— 건` | 구현 | CancelDropsLateResponse · SearchSendsFilterAndFillsTable · EnterSearches |
| `cancelSearch` | phase done(그대로) | `cancelSearch` — 세대 번호로 늦은 응답 버림, 보던 보기로 돌아감 | 구현 | CancelDropsLateResponse(고정 sleep 없이 더 늦은 두 번째 응답으로 확인) |
| `widenMonth` | 이번 달로 다시 검색 | 0건 카드 [이번 달로 넓히기](주 버튼) | 구현 | EmptyThenWidenToMonth · EmptyResetFilterSearchesAgain |
| `resetFilter` | 기본 조건으로 다시 검색 | 0건 카드 [필터 초기화](`S6-08-reset`) → 처음 조건(7일 · 시각대 켬 · 월~금 · 기본 유형) + `search()`, 칩 풀림 | 구현 | EmptyResetFilterSearchesAgain · OpenSearchFillsConditions |
| `r.pick` (카드/행) | sel 바꾸고 memo 닫기 | 선택 바뀌면 상세 갱신 · 메모 창 닫힘 · 스냅샷 요청 | 구현 | ViewToggleKeepsSelection · MemoClosesOnOtherSelection |
| `startAck` | 알람 연결이면 memo 열기, 아니면 바로 acked | 정보 이벤트 = `POST /events/{id}/ack`, 알람 연결 = 조치 메모 창 | 구현 | AcknowledgeInfoAndAlarmEvent |
| `confirmAck` | acked + memo 닫기 | `POST /alarms/{id}/resolve {memo}` → 확인됨, 실패면 메모 유지 + 알림 | 구현 | AcknowledgeInfoAndAlarmEvent |
| `closeMemo` | memo 닫기 | `S6-11-memo-cancel` | 구현 | MemoClosesOnOtherSelection |
| (알람 칸) `AL-… · 처리 중(나)` | 알람 링크 | 알람 번호 = 링크 → `alarm.open`, 뒤 글 = `data.alarm_state · alarm_owner`(처리 중(나) · 처리 중(이름) · 처리 완료 · 상향됨 · 미처리) | 구현 | AlarmHandlerText · IntentsFromSelection · RegionPathsAndAlarmHandler |
| (버튼) CSV | — | `GET /events?…&limit=100000&format=csv` → 저장(QSaveFile) + 알림 "n줄", 404 면 서버 준비 중 비활성 + 툴팁 | 구현 | CsvExportSavesFile |
| (링크) 이 시점 재생 · 내보내기 · 북마크 | 다른 화면 | `playback.open`(5초 전) · `export.open`(여러 개면 모두) · `bookmark.add`(아이콘 버튼 + B 키) · 오른쪽 단추 메뉴 `download.open` | 구현 | IntentsFromSelection · BookmarkIconAndKey |
| `setTheme` | 테마 | 공용 AppBar | 공용 | — |

## 2. 핸들러 대조 — Evidence.dc.html (S21)

| 와이어프레임 핸들러 | 상태 전환(명세) | 구현 | 상태 | 시험 |
|---|---|---|---|---|
| `f.pick` (거름 칩 6개) | filter 바꿈 | 전체 · ■ 잠금 · □ 북마크만 · ▲ 기한 임박 · ◆ 열람 요구 · 기한 지남(새로 더함), 0건이면 "해당하는 항목이 없습니다" | 구현 | EvidenceHandlers · BookmarksAndFilters |
| `r.pick` (행) | sel 바꾸고 unlock 닫기 | 상세 갱신(확인 창은 모달이라 선택이 바뀌기 전에 닫힘) | 구현 | EvidencePendingThenList |
| `openIntake` · `closeIntake` | 접수 칸 열고 닫기(취소 · 접수 둘 다 닫음) | `showIntake` · `closeIntake` · `submitIntake`(POST /subject-requests, 기한 = 접수일 + 10일) | 구현 | EvidenceHandlers |
| `askUnlock` | 확인 칸 열기(막는 것이 없을 때만) | `DangerConfirm`(영향 = 보존기간으로 언제 지워지는지 `unlockEffect` · 사유 필수 · 대상 이름 · 비밀번호 재확인, 기본 버튼 = 취소) | 구현(모달로 — 공용 위험 동작 규칙) | EvidencePendingThenList · EvidenceCellsAndUnlockEffect · UnlockEffectAndCameras |
| `cancelUnlock` | 확인 칸 닫기 | DangerConfirm [취소] · Esc | 구현 | (공용 DangerConfirm 시험) |
| `doUnlock` | lockMap[id] = false | `POST /bookmarks/{id}/unlock {reason, password}` → 다시 받기 | 구현 | EvidencePendingThenList |
| `lockNow` | lockMap[id] = true | `POST /bookmarks/{id}/lock {lock_until_us}`(6개월) | 구현 | EvidenceHandlers |
| (버튼) 기한 연장 | — | `extendCurrent` — 기한 + 6개월 | 구현 | — |
| (단계) 제공 · 종결 | 결재 뒤에만 | `request_step = provide` 이고 request.manage 일 때만 활성 → `POST /exports/{id}/close` | 구현 | EvidenceHandlers · EvidencePermissionsDisableWithTooltip |
| (링크) 재생 · 내보내기 · 가림 내보내기 상태 | 다른 화면 | `playback.open` · `export.open`(가림은 request 인자) | 구현 | — |
| (칸) 메모 | 고쳐 쓰기 | 고친 뒤 800ms 쉬거나 다른 항목으로 옮기면 `PUT /bookmarks/{id} {memo}`, 범례 끝 "저장됨 HH:mm", 실패면 알림 + 다시 보낼 수 있게 남김, 404 면 읽기 전용 + 서버 준비 중 | 구현 | EvidenceMemoSaves |

## 3. 요소 대조 — S6

| ID | 요소 | 와이어프레임 | 구현(전 → 후) | 상태 |
|---|---|---|---|---|
| S6-01 | 저장한 필터 | 칩 3개 + ? | 세그먼트 · "저장한 필터" · 칩(saved_filters) · ? — 칸이 없으면 "서버 준비 중 — 계정 레이아웃 saved_filters" | 맞춤 |
| S6-02 | 기간 | 칩 4+1(flex-wrap), 시작 ~ 끝 한 줄 | 칩 흐름 배치(전: 4열 격자가 패널 폭을 넘어 필터 오른쪽 — 건수 · ? — 가 잘림) · 시작 ~ 끝 한 줄 | 맞춤(칩이 조금 넓어 3+2 줄) |
| S6-03 | 시각대 · 요일 | 토글 칩 + ? · 22:00 ~ 06:00 · +1일 칩 · 요일 7칩, 처음 켬 · 월~금 | 같음 · 처음 켬 · 월~금. 칩 높이 24 를 QSS 로 고정(전: 공용 QToolButton min-height 28 때문에 요일 칩 아래 테두리가 잘림) | 맞춤 |
| S6-04 | 카메라 | 지역 트리(일부) · "18대" · ? | 지역 트리(`GET /regions`) — 일부 = "일부", 전부 = 수, 머리 "n / m대" · ? (지역이 없으면 평면 목록) | 맞춤(하위 카메라를 펼치는 꺾쇠가 더 있음) |
| S6-05 | 유형 | 6줄 · 체크 · 심각도 기호(의미 색) · 이름 · 건수, 처음 침입 · 라인 · 모션 | 같음 — 6줄(연결 끊김 · 녹화 실패 = camera.offline + recording.failed 묶음), 건수는 facets=type 합 | 맞춤 |
| S6-06 | 확인 상태 · 검색 · 필터 저장 | 콤보 · [검색] 주 버튼 · [필터 저장] | 같음, 위 줄 구분선 | 맞춤 |
| S6-07 | 시각대별 분포 | 24 막대 · 포함/제외 범례 · 기간 합계 · ? | `HourBars` — ac / ln3 막대 · 3시간마다 시각 · 고른 막대 테두리 + 말풍선 · 키보드 ←/→ · facets 없으면 그 구역만 서버 준비 중(전: 늘 서버 준비 중) | 맞춤 |
| S6-08 | 결과 머리 · 검색 중 | 건수 · 소요 · 시각 칩 · 권한 밖 n대 · 썸네일/목록 · CSV · ?, 검색 중 = 진행 카드 + 자리표시 8장 | 같음(머리 줄의 다운로드 · 내보내기 버튼은 빼고 오른쪽 단추 메뉴로), CSV 동작 · 진행 카드 · 자리표시 카드 | 맞춤 |
| S6-09 | 결과 카드 | 썸네일 카드 4열(스냅샷 · 시각 · 유형 · 확인 · 카메라 · 지역) | 카드(스냅샷 = GET /events/{id}/snapshot) · 카메라 칸 "이름 · 지역" · 열 수 = auto-fill 식 | 차이(3열 — 공용 창 틀 도크 띠 몫만큼 가운데가 좁음) |
| S6-10 | 선택 상세 | 스냅샷 190 · 유형 · 시각 · 카메라(지역 경로) · 원천 · 클립 · 확인 · 알람(링크 · 처리 중(나)) | 같음 — 카메라 "이름 · 주차장 › 지상 A구역", 알람 링크 + 처리 담당 | 맞춤 |
| S6-11 | 조치 · 조치 메모 | [이 시점 재생] [확인] [내보내기] 북마크 아이콘 · 메모(필수 + ?) | 같음 — 북마크는 고스트 아이콘 버튼(접근 이름 · 툴팁 "북마크 (B)") | 맞춤 |

## 4. 요소 대조 — S21

| ID | 요소 | 와이어프레임 | 구현(전 → 후) | 상태 |
|---|---|---|---|---|
| 머리 | 세그먼트 · ? · 잠긴 구간 412 GB · 볼륨 1.1% · [열람 요구 접수] | 세그먼트 바로 뒤 ?(`S21-help`) · 합계(서버 `locked_bytes` · `volume_percent`, 없으면 "잠금 n건") · [열람 요구 접수] | 맞춤 |
| S21-01 | 목록 | 거름 6 · 검색 · 6열(제목 + NODE 칩 · 카메라 · 구간 두 줄) · 범례 · 저장됨 14:31 | 거름 6 · 6열 — `EvidenceCellDelegate` 두 줄 칸(카메라 "외 n" 위 · 구간 mono 아래) · NODE 칩 · 줄 44 · 범례가 표 바로 아래 + "저장됨 HH:mm" | 맞춤(크기 칸은 공용 숫자 칸이라 세로 가운데) |
| S21-02 | 상세 | 구간 · 카메라 · 잠금 기한 · 사건 · 담당 · 연결 · 메모 · 버튼 | 같음 — 카메라 전부(cameras 배열), 메모는 고치면 저장 | 맞춤 |
| S21-03 | 잠금 효과 | ? 도움말 | 머리 ? 도움말 | 맞춤 |
| S21-04 | 잠금 해제 | 선 위 [잠금 해제] + ? · 막힘 "⊘ 열린 열람 요구 #12 …" · 칸 안 확인 | 선 + [잠금 해제](storage.manage 없으면 비활성 + "권한: storage.manage 필요") + ? · 막힘(열린 열람 요구 · 결재 대기 반출) · DangerConfirm 모달 | 맞춤(확인은 모달) |
| S21-05 | 열람 요구 | ◆ #12 · ▲ 기한 D-n · ? · 단계 알약 6(flex-wrap) · 요약 · [가림 내보내기 상태] [제공 · 종결] | 같음(단계 알약 흐름 배치 `S21-05-steps`, 단계는 서버 `request_step`, 제공 · 종결은 provide 단계 + request.manage 일 때만) · 접수 칸 | 맞춤 |

## 5. 화면 상태 6종

| 상태 | S6 | S21 |
|---|---|---|
| 불러오는 중 | 결과 = 진행 카드(스피너 · "검색 중…" · n대 · 기간 · [취소]) + 자리표시 카드 8장, 스냅샷 = "스냅샷 불러오는 중…", 저장한 필터 = "불러오는 중…" | 목록 전체 불러오는 중 |
| 빈 상태 | 0건 = 원인(기간 · 시각대 · 카메라 n대) + [이번 달로 넓히기] + [필터 초기화] | "북마크가 없습니다" + 다음 행동 / 거름 0건 = 표 아래 안내 |
| 오류 | 직전 결과를 다시 보이고 흐리게 + 띠 "검색하지 못했습니다 · 다시 시도" | 오류 카드 + 다시 시도 |
| 권한 없음 | 403 → 권한 없음(EVENT), 확인 403 → [확인] 비활성 + "권한: EVENT 필요" | 403 → 권한 없음(BOOKMARK), 전역 권한 없는 버튼 = 비활성 + 툴팁 |
| 서버 전환 중 | 503 · offline → 띠 "서버 전환 중 — 전환되면 다시 검색합니다", `sessionRestored` 에 다시 찾음 | 공용 세션 재로그인 뒤 탭 진입 때 다시 받음 |
| 저장 실패 | 확인 기록 실패 → 메모 유지 + 알림 "… · 다시 시도", CSV 파일 쓰기 실패 → 알림 | 잠금 · 해제 · 접수 · 메모 저장 실패 → 알림 "… · 다시 시도"(메모는 다시 보낼 수 있게 남김) |
| 서버 준비 중(추가) | 저장한 필터(layout 에 칸 없음) · 필터 저장 · CSV(404) · facets · 스냅샷 — 그 구역만 | GET /bookmarks 404 → 화면 전체, 접수 비활성 + 툴팁, 메모 PUT 404 → 메모 읽기 전용 + 툴팁 |

## 6. 비교 그림(2026-10-26)

- 만드는 법: `NVR_FIDELITY_OUT=<폴더> QT_QPA_FONTDIR=C:\Windows\Fonts ctest -R S6Fidelity` → `scripts/e2e-compare.ps1 -Board EventSearch -Client <폴더>\S6.png` · `-Board Evidence -Client <폴더>\S21.png`.
- 가짜 데이터: 캔버스 결과 12건 · facets · 지역(본관 › 정문 · 로비, 주차장, 별관 · 외곽) · 저장한 필터 3개(`night` 을 고른 상태) · 북마크 6건(로비 분실물 선택, 저장됨 14:31).
- 고친 것(이번 회차): 필터 패널 오른쪽 잘림(기간 칩 격자 → 흐름 배치), 칩 아래 테두리 잘림(칩 높이 QSS 고정), S21 범례를 표 바로 아래로, S21 크기 칸 위 맞춤 시도, 카드 열 수를 CSS auto-fill 식으로.

## 7. 남은 차이

- S6-09 카드 4열 → 3열: 공용 주 창의 왼쪽 · 오른쪽 접힌 도크 띠(각 약 40px)만큼 가운데가 좁아 180 최소 폭 카드가 4장 들어가지 않는다 — 공용 MainWindow 몫.
- S6-02 기간 칩: Qt 도구 버튼 여백이 CSS 보다 넓어 한 줄에 3개(와이어프레임 4개).
- S6-04 트리: 하위 카메라를 펼치는 꺾쇠가 지역 줄에 보인다(와이어프레임은 지역까지만).
- S6-06 [필터 저장]: 계정 레이아웃 저장은 공용 LayoutSync(If-Match 버전) 경로가 필요 — 생길 때까지 비활성 + 툴팁.
- S21-01 크기 칸: 공용 DataTable 숫자 칸이 세로 가운데로 그려 와이어프레임(위 줄)과 다르다.
- S21-04 확인: 와이어프레임은 상세 안 칸(alertdialog), 구현은 공용 DangerConfirm 모달(대상 이름 입력이 더해짐).
- 창 틀: 주 창 왼쪽 · 오른쪽 접힌 도크 띠와 AppBar 모양 · 창 최소 너비(1470)는 공용 MainWindow · AppBar 몫.
- 체크 상자: 공용 QSS 에 표시자 모양이 없어 이 화면 QSS 로 칠했다(체크 글리프 없이 채움) — 공용 요청.
- 북마크 아이콘: 공용 아이콘 묶음에 `bookmark-simple` 이 없어 화면 안에서 같은 격자로 그렸다 — 공용 요청.
