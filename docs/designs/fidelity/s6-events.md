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
| `sv.pick` (저장한 필터 칩) | saved 바꾸고 바로 검색 | 계정 레이아웃에 `saved_filters` 칸이 없어 칩 대신 `S6-01-state` 서버 준비 중, [필터 저장] 비활성 + 툴팁 | 서버 준비 중 | ElementIds |
| `pd.pick` (기간 칩) | period 만 바꿈(검색은 안 함) | `setPeriod` — 시작 · 끝 칸을 채우고 [검색] 강조(dirty) | 구현 | SearchSendsFilterAndFillsTable |
| `toggleTod` | tod 켜고 끔 → 시각대 줄 · 분포 흐림 | `S6-03-toggle` → 시각대 줄 표시, `+1일` 칩, 분포 막대 포함/제외 다시 칠함 | 구현 | TimeOfDayAndWeekday |
| `dw.pick` (요일) | dow[i] 토글 | `S6-03-dow-n` → `dow=1-4,6,7` 인자 + 받은 뒤 다시 거름 | 구현 | TimeOfDayAndWeekday · DowParamAndFacetsPath |
| `br.pick` (분포 막대) | hour 토글(같은 막대 = 해제), memo 닫기 | `pickHour` — 그 한 시간을 `tod_from/tod_to` 로 다시 찾고 분포는 유지, 결과 머리 칩 `HH시만 ✕`, 건수 = 그 시각 facets, 막대 테두리 + 말풍선 | 구현 | HourBarPickAndClear |
| `clearHour` (칩 ✕) | hour = -1 | `S6-08-hour` 클릭 → 전체 조건(facets 포함)으로 다시 | 구현 | HourBarPickAndClear |
| `viewThumb` · `viewList` | view 전환 | 세그먼트 `S6-08-thumbs` · `S6-08-list` → 카드(`S6-09-cards`) · 표(`S6-09-list`)가 같은 모델 · 선택 공유, `S6-09.view` | 구현 | ViewToggleKeepsSelection |
| `runSearch` | phase searching → done | `search()` — 검색 중 = 진행 카드 + [취소], 결과 머리 `— 건` | 구현 | SearchSendsFilterAndFillsTable · EnterSearches |
| `cancelSearch` | phase done(그대로) | `cancelSearch` — 세대 번호로 늦은 응답 버림 | 구현 | CancelDropsLateResponse(고정 sleep 없이 더 늦은 두 번째 응답으로 확인) |
| `widenMonth` | 이번 달로 다시 검색 | 0건 카드 [이번 달로 넓히기](주 버튼) | 구현 | EmptyThenWidenToMonth · EmptyResetFilterSearchesAgain |
| `resetFilter` | 기본 조건으로 다시 검색 | 0건 카드 [필터 초기화](`S6-08-reset`) → `resetFilter()` + `search()` | 구현 | EmptyResetFilterSearchesAgain |
| `r.pick` (카드/행) | sel 바꾸고 memo 닫기 | 선택 바뀌면 상세 갱신 · 메모 창 닫힘 · 스냅샷 요청 | 구현 | ViewToggleKeepsSelection · MemoClosesOnOtherSelection |
| `startAck` | 알람 연결이면 memo 열기, 아니면 바로 acked | 정보 이벤트 = `POST /events/{id}/ack`, 알람 연결 = 조치 메모 창 | 구현 | AcknowledgeInfoAndAlarmEvent |
| `confirmAck` | acked + memo 닫기 | `POST /alarms/{id}/resolve {memo}` → 확인됨, 실패면 메모 유지 + 알림 | 구현 | AcknowledgeInfoAndAlarmEvent |
| `closeMemo` | memo 닫기 | `S6-11-memo-cancel` | 구현 | MemoClosesOnOtherSelection |
| (링크) 이 시점 재생 · 내보내기 · 북마크 | 다른 화면 | `playback.open`(5초 전) · `export.open` · `bookmark.add`(아이콘 버튼 + B 키) · 다중 선택 `download.open` | 구현 | IntentsFromSelection · BookmarkIconAndKey |
| `setTheme` | 테마 | 공용 AppBar | 공용 | — |

## 2. 핸들러 대조 — Evidence.dc.html (S21)

| 와이어프레임 핸들러 | 상태 전환(명세) | 구현 | 상태 | 시험 |
|---|---|---|---|---|
| `f.pick` (거름 칩 6개) | filter 바꿈 | 전체 · ■ 잠금 · □ 북마크만 · ▲ 기한 임박 · ◆ 열람 요구 · 기한 지남(새로 더함), 0건이면 "해당하는 항목이 없습니다" | 구현 | EvidenceHandlers · BookmarksAndFilters |
| `r.pick` (행) | sel 바꾸고 unlock 닫기 | 상세 갱신(확인 창은 모달이라 선택이 바뀌기 전에 닫힘) | 구현 | EvidencePendingThenList |
| `openIntake` · `closeIntake` | 접수 칸 열고 닫기(취소 · 접수 둘 다 닫음) | `showIntake` · `closeIntake` · `submitIntake`(POST /subject-requests, 기한 = 접수일 + 10일) | 구현 | EvidenceHandlers |
| `askUnlock` | 확인 칸 열기(막는 것이 없을 때만) | `DangerConfirm`(영향 · 사유 필수 · 대상 이름 · 비밀번호 재확인, 기본 버튼 = 취소) | 구현(모달로 — 공용 위험 동작 규칙) | EvidencePendingThenList |
| `cancelUnlock` | 확인 칸 닫기 | DangerConfirm [취소] · Esc | 구현 | (공용 DangerConfirm 시험) |
| `doUnlock` | lockMap[id] = false | `POST /bookmarks/{id}/unlock {reason, password}` → 다시 받기 | 구현 | EvidencePendingThenList |
| `lockNow` | lockMap[id] = true | `POST /bookmarks/{id}/lock {lock_until_us}`(6개월) | 구현 | EvidenceHandlers |
| (버튼) 기한 연장 | — | `extendCurrent` — 기한 + 6개월 | 구현 | — |
| (단계) 제공 · 종결 | 결재 뒤에만 | `request_step = provide` 이고 request.manage 일 때만 활성 → `POST /exports/{id}/close` | 구현 | EvidenceHandlers · EvidencePermissionsDisableWithTooltip |
| (링크) 재생 · 내보내기 · 가림 내보내기 상태 | 다른 화면 | `playback.open` · `export.open`(가림은 request 인자) | 구현 | — |

## 3. 요소 대조 — S6

| ID | 요소 | 와이어프레임 | 구현(전 → 후) | 상태 |
|---|---|---|---|---|
| S6-01 | 저장한 필터 | 칩 3개 + ? | 탭 세그먼트를 줄 맨 앞에 옮겨 담 · "서버 준비 중 — saved_filters" + ? | 서버 준비 중 |
| S6-02 | 기간 | 칩 4+1, 시작 ~ 끝 한 줄 | 칩 테두리(ln2 · 켜짐 acb/ac/act) · 4+1 배치 · 시작 ~ 끝 한 줄(전: 두 줄 + 라벨) | 맞춤 |
| S6-03 | 시각대 · 요일 | 토글 칩 + ? · 22:00 ~ 06:00 · +1일 칩 · 요일 7칩 | 같음(요일 칩 28px 고정 — 전: 일요일이 잘림) · dow 서버 인자 | 맞춤 |
| S6-04 | 카메라 | 지역 트리(일부) · "18대" · ? | 평면 목록(체크 표시를 토큰으로 칠함) · "n대" · ? | 차이(트리) |
| S6-05 | 유형 | 체크 · 심각도 기호(의미 색) · 이름 · 건수 | 같음 — 건수는 facets=type, 기호는 facets severity(없으면 기본 우선순위). 심각도 콤보 제거 | 맞춤 |
| S6-06 | 확인 상태 · 검색 · 필터 저장 | 콤보 · [검색] 주 버튼 · [필터 저장] | 같음, 위 줄 구분선 | 맞춤 |
| S6-07 | 시각대별 분포 | 24 막대 · 포함/제외 범례 · 기간 합계 · ? | `HourBars` — ac / ln3 막대 · 3시간마다 시각 · 고른 막대 테두리 + 말풍선 · 키보드 ←/→ · facets 없으면 그 구역만 서버 준비 중(전: 늘 서버 준비 중) | 맞춤 |
| S6-08 | 결과 머리 | 건수 · 소요 · 시각 칩 · 권한 밖 n대 · 썸네일/목록 · CSV · ? | 같음 + 다운로드 · 내보내기(S23 다중 선택 진입점, 고스트), CSV 는 서버 준비 중 비활성 | 맞춤(+진입점) |
| S6-09 | 결과 카드 | 썸네일 카드 4열(스냅샷 · 시각 · 유형 · 확인 · 카메라) | `EventCardDelegate` 카드(스냅샷 = GET /events/{id}/snapshot, 없으면 영상 바탕 + 안내) · 목록 표 | 맞춤 |
| S6-10 | 선택 상세 | 스냅샷 190 · 유형 · 시각 · 카메라 · 원천 · 클립 · 확인 · 알람 | 같음(스냅샷 실제 요청, 404 면 서버 준비 중) · 알람 = "AL-… · 확인에 조치 메모 필요" | 맞춤 |
| S6-11 | 조치 · 조치 메모 | [이 시점 재생] [확인] [내보내기] 북마크 아이콘 · 메모(필수 + ?) | 같음 — 북마크는 고스트 아이콘 버튼(접근 이름 · 툴팁 "북마크 (B)") | 맞춤 |

## 4. 요소 대조 — S21

| ID | 요소 | 와이어프레임 | 구현(전 → 후) | 상태 |
|---|---|---|---|---|
| 머리 | 세그먼트 · ? · 잠긴 구간 412 GB · 볼륨 1.1% · [열람 요구 접수] | 따로 있던 탭 줄 · 제목 줄을 없애고 세그먼트를 위 줄 맨 앞에. 합계는 서버 `locked_bytes` · `volume_percent`(없으면 "잠금 n건") | 맞춤(? 는 공용 규칙대로 줄 끝) |
| S21-01 | 목록 | 거름 6 · 검색 · 6열(카메라 · 구간 두 줄) · 범례 | 거름 6 · 7열 한 줄(제목 굵게 · 노드는 " · NODE-B" · 상태 기호 · 기한 ▲ D-n evt 굵게 · ◆ 사건) · 범례 | 차이(두 줄 칸 · NODE 칩) |
| S21-02 | 상세 | 구간 · 카메라 · 잠금 기한 · 사건 · 담당 · 연결 · 메모 · 버튼 | 같음 + 저장 노드(있을 때만) | 맞춤 |
| S21-03 | 잠금 효과 | ? 도움말 | 머리 ? 도움말 | 맞춤 |
| S21-04 | 잠금 해제 | 선 위 [잠금 해제] + ? · 막힘 "⊘ 열린 열람 요구 #12 …" · 칸 안 확인 | 선 + [잠금 해제](storage.manage 없으면 비활성 + "권한: storage.manage 필요") + ? · 막힘(열린 열람 요구 · 결재 대기 반출) · DangerConfirm 모달 | 맞춤(확인은 모달) |
| S21-05 | 열람 요구 | ◆ #12 · ▲ 기한 D-n · ? · 단계 알약 6 · 요약 · [가림 내보내기 상태] [제공 · 종결] | 같음(단계는 서버 `request_step`, 지금 단계만 강조, 제공 · 종결은 provide 단계 + request.manage 일 때만) · 접수 칸 | 맞춤 |

## 5. 화면 상태 6종

| 상태 | S6 | S21 |
|---|---|---|
| 불러오는 중 | 결과 = "검색 중…" 카드 + 머리 [취소], 스냅샷 = "스냅샷 불러오는 중…" | 목록 전체 불러오는 중 |
| 빈 상태 | 0건 = 원인(기간 · 시각대 · 카메라 n대) + [이번 달로 넓히기] + [필터 초기화] | "북마크가 없습니다" + 다음 행동 / 거름 0건 = 표 아래 안내 |
| 오류 | 직전 결과를 다시 보이고 흐리게 + 띠 "검색하지 못했습니다 · 다시 시도" | 오류 카드 + 다시 시도 |
| 권한 없음 | 403 → 권한 없음(EVENT), 확인 403 → [확인] 비활성 + "권한: EVENT 필요" | 403 → 권한 없음(BOOKMARK), 전역 권한 없는 버튼 = 비활성 + 툴팁 |
| 서버 전환 중 | 503 · offline → 띠 "서버 전환 중 — 전환되면 다시 검색합니다", `sessionRestored` 에 다시 찾음 | 공용 세션 재로그인 뒤 탭 진입 때 다시 받음 |
| 저장 실패 | 확인 기록 실패 → 메모 유지 + 알림 "… · 다시 시도" | 잠금 · 해제 · 접수 실패 → 알림 "… · 다시 시도" |
| 서버 준비 중(추가) | 저장한 필터 · CSV · facets · 스냅샷 — 그 구역만 | GET /bookmarks 404 → 화면 전체, 접수 비활성 + 툴팁 |

## 6. 남은 차이

- S6-04 카메라: 지역 트리(하위 일부면 "일부")가 아니라 평면 목록 — `GET /regions` 트리 구성은 S11 공용 트리 부품이 생기면 바꾼다.
- S6-01 저장한 필터 · S6-08 CSV: 서버(계정 레이아웃 `saved_filters` · `format=csv`) 준비 중이라 비활성.
- S21-01 표: "카메라 · 구간" 두 줄 칸 · NODE-B 칩 대신 한 줄 칸(행 28 규칙) · 제목 뒤 " · NODE-B".
- S21-04 확인: 와이어프레임은 상세 안 칸(alertdialog), 구현은 공용 DangerConfirm 모달(대상 이름 입력이 더해짐).
- 창 틀: 주 창 왼쪽 · 오른쪽 접힌 도크 띠와 AppBar 모양 · 창 최소 너비(1470)는 공용 MainWindow · AppBar 몫.
- 체크 상자: 공용 QSS 에 표시자 모양이 없어 이 화면 QSS 로 칠했다(체크 글리프 없이 채움) — 공용 요청.
- 북마크 아이콘: 공용 아이콘 묶음에 `bookmark-simple` 이 없어 화면 안에서 같은 격자로 그렸다 — 공용 요청.
