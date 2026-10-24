# 결정 기록 — c6 S1 라이브 작업 공간

## 1. 분할 프리셋 아이콘 수(설계 문서 4개 vs 캔버스 5개)
- options: (a) 설계 문서대로 1 · 2×2 · 3×3 · 4×4 병합 4개 (b) 캔버스(Main.dc.html)대로 1+7 까지 5개
- chosen: (b)
- why: 공통 규약 "다르면 캔버스가 이긴다".
- effect: `screens/live/live_presets.cpp` 의 `gridPresets()` 표 한 줄을 빼면 4개가 된다. 4×4 병합은 캔버스처럼 왼쪽 위 2×2(엔진의 "1+12" 는 가운데 2×2 라 쓰지 않음).

## 2. 프리셋을 그리드에 적용하는 방법(LayoutModel 에 그리드를 통째로 바꾸는 함수가 없음)
- options: (a) LayoutModel 에 setGrid 추가(기반 API 변경 — 이 카드 범위 밖) (b) 기존 함수(setGridSize → unmerge/merge → setCellCamera)를 차례로 불러 같은 결과를 만든다 (c) replace 로 레이아웃 통째 교체
- chosen: (b)
- why: 기반 공개 API 를 바꾸지 않고, replace 는 분리 창 복원 · 동기화까지 건드린다.
- effect: 적용 한 번에 gridChanged 가 여러 번 난다(그리드가 몇 번 다시 맞춰진다). 나중에 `LayoutModel::setGrid(tab, Grid)` 가 생기면 `applyGridPreset` 끝부분만 그 한 줄로 바꾸면 된다.

## 3. 넘친 카메라("탭에 숨김으로 남기고 알림")
- options: (a) 탭 extra 에 숨김 목록 저장 (b) 상태 표시줄 알림만
- chosen: (b) — "칸이 모자라 카메라 n대가 빠졌다: 이름…"(10초)
- why: LayoutModel 에 탭 extra 를 쓰는 함수가 없고, 숨김 카메라를 다시 꺼내는 화면(S2)은 c9 몫이다.
- effect: 숨김 목록이 필요하면 레이아웃 모델에 탭 extra 쓰기가 생긴 뒤 `LiveScreen` 의 presetApplied 처리에서 저장하면 된다.

## 4. 화면 최상위 objectName · 탭 바 objectName
- options: (a) 규약대로 "S1" · "S1-09" 로 바꾼다 (b) 기존 "livePage" · "liveTabs" 를 유지한다
- chosen: (b)
- why: tests/app/app_test.cpp 와 기존 시나리오(s1-smoke · s1-tile-*)가 `livePage` · `liveTabs` 와 "탭 바의 부모 = livePage" 를 쓴다(그 파일들은 이 카드가 고칠 수 없다).
- effect: 탭 바 줄의 나머지 요소는 S1-09-new · S1-09-status · S1-09-menu(-detach|-rename|-edit|-rotation|-close). 바꾸려면 app_test · 시나리오와 함께 고친다.

## 5. 도구줄 · 배너 위치
- options: (a) LivePage 안(가운데 열 폭) (b) 주 창 위쪽 QToolBar(도크 위를 가로질러 창 폭 전체)
- chosen: (b) — 배너(S1-17-bar, 모든 작업 공간) → 줄바꿈 → 라이브 도구줄(S1-toolbar-bar, 라이브일 때만)
- why: 캔버스에서 도구줄 · 배너가 카메라 트리 위까지 창 폭 전체를 쓴다. ScreenContext 의 window(QMainWindow)로 할 수 있다.
- effect: `LiveScreen` 생성자의 topBar 두 줄. 이벤트 도크도 라이브가 아닐 때 숨긴다.

## 6. "모니터로 분리" 아이콘
- options: (a) res/icons 에 Phosphor SVG 추가 (b) 직접 그리기
- chosen: (b) — 캔버스 SVG 와 같은 모양(모니터 + 옆 창)을 QPainter 로 그림
- why: 이 카드가 쓸 수 있는 경로에 res/icons 가 없다.
- effect: 필요한 변경 — `apps/nvr-client/res/icons/` 에 Phosphor 원본(예: `monitor-arrow-up.svg`)을 더하면 `live_toolbar.cpp` 의 `detachGlyph` 를 `ui::themedIcon` 한 줄로 바꾼다.

## 7. 이벤트 패널 수신 · "수신 중단 n초" 판정
- options: (a) SSE 연결 상태를 직접 본다(SessionManager 가 공개하지 않음) (b) 세션 상태(Online 이 아니면 중단)
- chosen: (b) + 15초마다 GET /api/v1/events(최근 24시간, 100개)로 다시 채움
- why: 서버에 SSE 스트림(GET /api/v1/events/stream)이 아직 없어 SSE 만으로는 새 이벤트가 오지 않는다. SessionManager 의 SSE 상태는 기반 API 라 바꾸지 않았다.
- effect: 서버 필요: `GET /api/v1/events/stream`(event: event, data {id, camera_id, type, severity, start_us, data.alarm_id}). SSE 가 생기면 `EventPanel::kReloadMs` 를 늘리거나 없애면 된다.

## 8. 이벤트 스냅샷 이미지
- options: (a) snapshot_path 를 직접 그린다 (b) 엔드포인트가 생길 때까지 두지 않는다
- chosen: (b)
- why: 서버에 스냅샷을 내려 주는 엔드포인트가 없다(가짜 이미지는 쓰지 않는다). 도움말에 필요한 엔드포인트를 적었다.
- effect: 서버 필요: `GET /api/v1/events/{id}/snapshot`(JPEG). 생기면 `EventPanel::makeRow` 에 썸네일 QLabel 을 더한다.

## 9. 알람 연결 이벤트 판단 · alarm.resolve 인자
- options: 이벤트 data.alarm_id / 상위 alarm_id / 심각도 기준
- chosen: data.alarm_id(없으면 상위 alarm_id)가 있으면 알람 연결 — [확인]은 POST 하지 않고 `alarm.resolve {alarm, event, camera, type, at_us}` 의도로 넘긴다
- why: 서버 이벤트에 알람 연결 필드가 아직 없다(알람 API 가 없음). 메모 창(S1-19)은 알람 카드 몫이다.
- effect: 서버 필요: 이벤트의 `data.alarm_id`. 이름이 다르면 `liveEventFromJson` 한 곳만 고친다.

## 10. PTZ 서버 계약
- options: (a) 가짜 컨트롤 (b) 실제 호출로 판정 — GET /api/v1/cameras/{id}/ptz 로 기능 확인, 조작은 POST 같은 경로 {action: move|zoom|home|preset, pan, tilt, zoom, preset}
- chosen: (b)
- why: 서버에 PTZ API 가 없어 지금은 404 → "서버 준비 중". 계약이 정해지면 경로 · 본문만 맞춘다.
- effect: 서버 필요: `GET /api/v1/cameras/{id}/ptz`({presets:[{token,name}]}) · `POST /api/v1/cameras/{id}/ptz`.

## 11. 상태 표시줄 값의 출처
- options: (a) 서버 값만 (b) 서버 health + 이 PC 타일
- chosen: (b) — 녹화 n/N · 노드 역할 · 암호 모듈 = GET /api/v1/system/health, 연결 n/N · 디코더 HW/SW = 이 화면 타일
- why: health 에 연결 수 · 저장 사용률 · 예상 보존 · 복제 지연이 없다. 모르는 값은 그리지 않거나 "—".
- effect: 서버 필요: system/health 에 `connected` · 볼륨 사용률 · 예상 보존 · 복제 지연. 생기면 `LiveStatusBar::refreshTexts` 에 항목을 더한다. 항목은 기본 항목(저장 대기 · 노드 · 연결됨) 왼쪽에 넣었다(알림 글자 자리를 남기려고 insertPermanentWidget(0)).

## 12. 탭 닫기 되돌리기 구현
- options: (a) 닫는 길마다(닫기 단추 · Ctrl+W · 빈 탭 [탭 닫기]) 토스트 (b) LivePage 가 모델의 tabsChanged 를 지난번 탭 목록과 비교해 사라진 탭을 알림 → 한 곳에서 토스트
- chosen: (b). 되돌리기는 지난 탭 내용(id · 이름 · 그리드 · 순환 설정)을 같은 자리에 넣은 레이아웃으로 `replace` + 즉시 저장(flush). Ctrl+Z = 동작 `live.undo`(그리드 범위).
- why: Ctrl+W · 빈 탭 [탭 닫기]는 조립 · 그리드(다른 카드)가 처리한다 — 그 코드를 고치지 않고 모든 길을 덮는다.
- effect: replace 는 서버 판과 같은 길이라 분리 창 복원 비교가 한 번 돈다(내용이 같으면 아무것도 안 한다).

## 13. live.focusCamera 의 동작
- options: (a) 있는 탭으로 가서 고르기만 (b) 없으면 활성 탭의 첫 빈 칸에 놓기 (c) 없으면 지금 칸을 바꾸기
- chosen: (a) + (b) — 활성 탭 먼저, 다른 탭에 있으면 그 탭으로, 어디에도 없으면 첫 빈 칸(빈 칸이 없으면 알림, 있는 카메라는 덮지 않음)
- why: 알람 · 트리 · 지도에서 "그 카메라 보기" 로 부를 때 화면을 망가뜨리지 않는 쪽.
- effect: `LiveScreen::focusCamera` 한 함수.

## 14. 이벤트 패널 열고 닫기 키 · 메뉴
- options: Ctrl+E / Ctrl+Shift+V / 키 없음, 보기 메뉴에 넣기 / 넣지 않기
- chosen: Ctrl+E(라이브 범위), 동작 `live.events.toggle`. 보기 메뉴에는 넣지 않았다 — 패널 ✕ · Ctrl+E · 명령 팔레트(Ctrl+K, 등록된 동작 전부)로 연다.
- why: 기본 동작 표에 없는 키이고, E2E 시나리오가 다시 열 길이 필요하다. 보기 메뉴에 넣으면 `tests/app/app_test.cpp` 의
  `ScreensInstalledAfterLoginBuildMenu` 가 "하위 메뉴 2개"(시험이 직접 더한 파일 · 도구)를 단언해 깨진다 — 그 파일은 이 카드가 못 고친다.
- effect: 필요한 변경 — app_test 의 그 단언을 "시험이 더한 메뉴가 있다" 로 바꾸면 `LiveScreen` 생성자에
  `ctx_.host->addMenuAction("보기", "live.events.toggle")` 한 줄을 더한다.

## 15. 아래 타임라인 기본 배율 · 범위
- options: 24h / 1h(지금 가운데)
- chosen: 오늘 0~24시 범위, 1h 배율(재생 헤드 = 지금, 1초마다), 30초마다 · 탭 · 그리드가 바뀌면 다시 받음. 레인 4개가 넘으면 스크롤.
- why: 라이브 관제에서는 최근 구간이 중요하다. 배율 단추로 24h 까지 넓힐 수 있다.
- effect: `LiveTimeline` 생성자의 `setScale(H1)`.

## 16. 타일 쪽(c5) 공개 API 에 기대던 두 곳 — c5 가 되돌려진 판에서 빌드가 깨짐
- options: (a) c5 API(GridView::setFailover · gridEditRequested 신호)를 그대로 쓰고 c5 합류를 기다린다 (b) 두 곳을 빼 버린다 (c) 있으면 쓰고 없으면 건너뛴다(컴파일 시 `requires` 검사 · 실행 시 신호 이름 검사)
- chosen: (c)
- why: 앞선 시도는 c5 가 들어 있던 판 위에서 만들어져, c5 가 되돌려진 통합 브랜치에 합치자 빌드가 깨졌다. c5 는 지금 병렬로 다시 만들어지는 중이라 어느 쪽 판과 합쳐질지 모른다.
- effect: c5 가 없으면 전환 중 타일 정지 표시(T12)와 빈 탭 [분할 편집] → grid.edit 연결만 빠지고(배너 · 탭 메뉴 [그리드 편집]은 그대로), c5 가 들어오면 고치지 않아도 자동으로 이어진다. c5 가 확정되면 `live_screen.cpp` 의 `setGridFailover` 와 `live_page.cpp` 의 문자열 connect 를 직접 호출로 되돌리면 된다.
