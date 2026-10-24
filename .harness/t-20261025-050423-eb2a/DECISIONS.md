# 결정 기록 — c12 S6 이벤트 검색 · S21 북마크 · 증거 보존 · 열람 요구

## 1. S6 와 S21 을 한 작업 공간에 어떻게 두나
- options: (a) 작업 공간 위젯 하나 = 위 탭(이벤트 검색 · 북마크 · 증거 보존) + 아래 QStackedWidget (b) S21 을 설정 페이지 · 별도 창으로
- chosen: (a) `EventsWorkspace`(objectName `eventsWorkspace`) — 탭 단추 `S6-tab` · `S21-tab`, 화면 최상위는 각각 `S6` · `S21`
- why: 설계 문서 "S6 옆 탭", 캔버스 Evidence 의 머리 seg(이벤트 검색 | 북마크 · 증거 보존). `setWorkspacePage(Events)` 는 위젯 하나만 받는다.
- effect: 캔버스 S6 에는 이 탭 줄이 없어 비교 이미지에서 한 줄(36px) 아래로 밀린다. `events_workspace.cpp` 에서 탭 줄을 S21 머리로 옮기면 바뀐다.

## 2. 서버에 없는 S6 요소를 어떻게 보이나
- options: (a) 받은 결과로 분포 · 건수를 계산해 그림 (b) 해당 구역만 ServerPending
- chosen: (b) — S6-07 시각대별 분포(`facets=hour`), S6-05 유형별 건수(`facets=type`, 도움말에만), S6-10 스냅샷(`GET /events/{id}/snapshot`), 썸네일 보기 · CSV 단추(꺼짐 + 툴팁), S6-01 저장한 필터(계정 레이아웃 `saved_filters`)
- why: 받은 한 묶음(200건)으로 그린 분포는 실제와 달라 가짜 데이터가 된다(공통 규약). 레이아웃 문서는 `layout/` 영역(이 카드 경로 밖)이 소유한다.
- effect: 결과 머리의 건수는 받은 수 + "+"(더 있음) — 서버가 전체 건수를 주면 `refreshHeader` 에서 바꾼다. "권한 밖 n대 제외" 칩도 서버 값이 없어 넣지 않았다.

## 3. 요일 거름(dow)
- options: (a) 서버 인자 `dow`(서버에 없음 — 서버가 모르는 인자는 무시) (b) 받은 뒤 클라이언트에서 거름 (c) 요일 단추를 빼기
- chosen: (b) `matchesDow` — 자정을 넘기는 시각대의 새벽은 앞 날의 요일로 센다(설계 "요일은 시작 시각 기준")
- why: 캔버스 · 설계에 있는 조건이고, 서버 `tod_from` · `tod_to` 는 있으니 요일만 남는다.
- effect: 거른 뒤 표가 차지 않으면 다음 커서를 이어 받는다. 서버에 `dow` 가 생기면 `eventsPath` 에 싣고 `fetch` 의 거름을 빼면 된다.

## 4. 결과 보기: 썸네일 카드 대신 DataTable 목록
- options: (a) 캔버스처럼 썸네일 카드 기본 (b) 목록(DataTable) 기본, 썸네일 단추는 서버 준비 중
- chosen: (b)
- why: 카드 목표가 "결과 표(DataTable) + 스냅샷 미리보기", 썸네일 이미지는 서버에 없다(빈 카드만 늘어놓게 된다).
- effect: 비교 이미지에서 가운데가 카드 격자 대신 표로 보인다.

## 5. 카메라 고르기: 지역 트리 대신 체크 목록
- options: (a) 지역 · 그룹 트리 체크(하위 일부면 "일부") (b) `GET /cameras` 평면 체크 목록, 아무것도 안 고르면 전부
- chosen: (b)
- why: 카메라 트리 부품은 다른 카드(camera_tree) 영역이고 공용 위젯으로 나와 있지 않다. 재생(S4)도 같은 방식.
- effect: `S6-04-list`. 공용 트리가 생기면 `buildFilterPanel` 의 S6-04 만 바꾸면 된다.

## 6. 심각도 거름을 따로 둠
- options: (a) 캔버스대로 유형 옆 기호만 (b) 카드 목표대로 심각도 칸 추가
- chosen: (b) 콤보 `S6-05-severity`(전체 · ▲ 높음 이상 · ◆ 심각만) → 서버 `severity`(최소값)
- why: 카드 목표에 "심각도" 필터가 있고 서버도 받는다. 캔버스에 없는 요소라 유형 묶음 아래에 작게 둔다.
- effect: 빼려면 `buildFilterPanel` 에서 콤보만 지우면 된다.

## 7. "필터 초기화" · 빈 상태 행동
- options: (a) 빈 상태 카드에 단추 둘(ScreenState 는 하나만 받음) (b) 빈 상태 = [이번 달로 넓히기], [필터 초기화] 는 필터 머리
- chosen: (b) `S6-reset`
- why: `ui/kit/ScreenState::showEmpty` 의 행동은 하나 — 공용 부품을 바꾸지 않는다.
- effect: 캔버스와 단추 자리가 다르다.

## 8. 알람 연결 이벤트의 확인
- options: (a) `POST /events/{id}/ack` 로 메모 없이 (b) 조치 메모(필수) → `POST /alarms/{id}/resolve {memo, event_id}`
- chosen: (b)
- why: 설계 결정 "알람에 연결된 이벤트는 어디서 확인해도 같은 조치 메모 창". 서버에 알람 엔드포인트가 없어 지금은 404 → "서버 준비 중 — POST /api/v1/alarms/{id}/resolve" 알림.
- effect: 정보 이벤트(알람 없음)는 실제 ack 로 바로 확인된다.

## 9. S21 잠금 해제 확인 창의 비밀번호 재확인
- options: (a) `ui/kit/DangerConfirm` 에 비밀번호 칸 추가(공용 부품 — 경로 밖) (b) 이 화면에서 만든 확인 창의 버튼 줄 앞에 칸을 끼움 (c) 비밀번호 없이
- chosen: (b) — `S21-04-password`, 비어 있으면 [해제] 꺼짐, `POST /bookmarks/{id}/unlock {reason, password}`
- why: 캔버스 · 설계 S21-04 가 요구하고, 공용 부품은 고칠 수 없다.
- effect: `DangerConfirm` 에 비밀번호 옵션이 생기면 `EvidencePage::askUnlock` 의 끼움 코드를 그것으로 바꾸면 된다.

## 10. S21 서버 계약(지금 서버에 없음 — 화면은 ServerPending)
- chosen: 아래 모양을 가정했다. 실제 서버가 다르면 `bookmarksFromJson` · `EvidencePage::post` 경로만 고친다.
- 서버 필요: `GET /api/v1/bookmarks` → `{"bookmarks":[{id, camera, at_us, end_us?, name?, locked?, lock_until_us?, case_no?, owner?, node?, memo?, request_id?, size_bytes?}], "locked_bytes"?, "volume_percent"?}` (재생 S4 의 `?cameras=&from=&to=` 와 같은 엔드포인트, 인자 없으면 전부)
- 서버 필요: `POST /api/v1/bookmarks/{id}/lock {lock_until_us}`(증거 잠금 · 기한 연장 — 기본 6개월), `POST /api/v1/bookmarks/{id}/unlock {reason, password}`(storage.manage)
- 서버 필요: `POST /api/v1/subject-requests {requester, received, due, detail}`(request.manage, 기한 = 접수일 + 10일)
- 서버 필요: `POST /api/v1/alarms/{id}/resolve {memo, event_id}`, `GET /api/v1/events?facets=hour|type`, `GET /api/v1/events/{id}/snapshot`, `GET /api/v1/events` 의 전체 건수 · 권한 밖 제외 대수, CSV 내려받기(감사 기록)
- 열람 요구의 단계 상태(접수 → 잠금 → 가림 내보내기 → 결재 → 제공 · 종결)는 서버가 주지 않아 상세에는 [가림 내보내기](export.open, `request` 인자 포함)와 꺼진 [제공 · 종결]만 둔다.
- 잠긴 구간 합계는 서버 값(`locked_bytes` · `volume_percent`)이 없어 머리에 "잠금 n건" 만 보인다.

## 11. "이벤트" 메뉴 항목을 넣지 않음
- options: (a) `host->addMenuAction("이벤트", workspace.events)` (b) 넣지 않음(단축키 Ctrl+Shift+E · AppBar 로 진입)
- chosen: (b)
- why: `tests/app/app_test.cpp` 의 `ScreensInstalledAfterLoginBuildMenu` 가 주 메뉴 하위 메뉴 수를 2개로 단언한다(재생 카드 c8 결정 9와 같은 이유). 그 시험은 경로 밖.
- effect: 그 시험을 고친 뒤 `screens/event_search/install.cpp` 끝에서 addMenuAction 을 부르면 된다. S21 의 단축키 B 도 지금은 재생 범위(playback.bookmark)가 쓰고 있어 붙이지 않았다.
