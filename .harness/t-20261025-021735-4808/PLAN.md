# PLAN — c6 S1 라이브 작업 공간(도구줄 · 탭 바 · 아래 타임라인 · 이벤트 스냅샷 패널 · 상태 표시줄 · 전환 배너)

## 목표
Main.dc.html(캔버스) · 설계 문서 S1 대로 `apps/nvr-client/src/screens/live` 를 채운다. 타일 내부(c5) · 카메라 트리(c4)는
그 API 만 쓴다. 시험 `tests/screens_live/`, 시나리오 `e2e/scenarios/s1-live-*.json`.

## 코드 위치(새로 온 사람용)
- `src/screens/live/install.cpp` — `installLive(ctx)`: 조립(AppController)이 이미 만들어 둔 `LivePage`(objectName `livePage`)를
  주 창에서 찾아 `LiveScreen` 을 붙인다. AppController · installers.h 는 고치지 않았다.
- `live_page.*` — 탭 바 줄(닫기 단추 · 끌어서 순서 · 오른쪽 클릭 메뉴 · [+] · 오른쪽 상태 글자) + 활성 탭 그리드.
  탭이 사라지면(어떤 길이든) `tabClosed` 신호. `withTabRestored` · `tabMeta` 순수 함수. 생성자 · 기존 공개 함수는 그대로.
- `live_toolbar.*` — S1-03 프리셋 5개(썸네일 직접 그림) · S1-04 편집 · S1-05 순환 · S1-06 분리 · ? · S1-07 검색 · 명령.
- `live_presets.*` — 프리셋 표 · 모양 판정 · 적용(카메라 행 우선 다시 채움, 넘친 카메라 반환).
- `live_rotation.*` — 탭 순환 타이머(dwell_s, in_rotation, 심각 알람 대기면 멈춤).
- `event_panel.*` — S1-14 실시간 이벤트(GET /events 최근 24h + SSE event, [확인] POST ack, 알람 연결 → alarm.resolve).
- `ptz_panel.*` — S1-15(GET /cameras/{id}/ptz 로 판정, 지금 서버엔 없어 ServerPending).
- `live_timeline.*` — 아래 패널, c7 TimelineWidget + RecordingIndexClient. 깃발/클릭 → openRequested.
- `live_status.*` — S1-16 상태 표시줄 묶음. `failover_banner.*` — S1-17.
- `live_screen.*` — 위 전부를 ScreenHost · 세션 · 동작 · 의도에 잇는 곳.

## 진행
- [x] 기존 코드 · 캔버스 · 설계 문서 읽기(캔버스 렌더: `scripts/e2e-compare.ps1 -Board S1 -Out $TEMP\s1.png`)
- [x] 프리셋 · 순환 · 탭 되돌리기 순수 로직
- [x] LivePage 탭 바 확장(기존 objectName livePage · liveTabs 유지 — app_test 가 씀)
- [x] 도구줄 · 배너(주 창 위쪽 QToolBar 두 줄) · 이벤트/PTZ 오른쪽 도크("events") · 아래 타임라인 · 상태 표시줄
- [x] 의도 live.focusCamera, 동작 live.undo(Ctrl+Z) · live.events.toggle(Ctrl+E, 보기 메뉴)
- [x] 시험 tests/screens_live/live_test.cpp 19개
- [x] 시나리오 4개(s1-live-preset · s1-live-tab-undo · s1-live-events · s1-live-timeline-flag) — JSON 검사만 함
- [ ] 헤디드 E2E 실행 · data/e2e/compare 비교 이미지 — 이번에 돌리지 않음(아래 "남은 일")

## 확인(명령 · 결과)
- 빌드: `cmake --build build/check --config Release --target nvr_client_screens_live_test` → 경고 · 오류 없음
- `build/check/bin/Release/nvr_client_screens_live_test.exe`(QT_QPA_PLATFORM=offscreen, Qt · FFmpeg bin 을 PATH 에) → 19개 통과
- 전체 검사 1회차 `scripts/check.ps1` → 699개 중 1개 실패: `AppTest.ScreensInstalledAfterLoginBuildMenu`(보기 메뉴에 항목을 더해
  하위 메뉴가 3개가 됨). 메뉴 항목을 빼서 고침(DECISIONS 14) → `nvr_client_app_test.exe` 3개 · `nvr_client_screens_live_test.exe` 통과.
- 전체 검사 2회차 `scripts/check.ps1` → 699개 중 클라이언트 시험은 모두 통과, `onvif_sim_tests` 1개만 실패(ffprobe 가 고정 포트
  28554 RTSP 에서 60초 시간 초과 — 1회차에는 통과, 클라이언트와 무관). `ctest -R onvif_sim_tests` 로 다시 돌리니 통과.
- 화면 비교(offscreen): 임시 시험으로 1440×900 조립 화면(가짜 서버 데이터 · 영상 없음)을 PNG 로 찍고
  `scripts/e2e-compare.ps1 -Board S1 -Client $TEMP\live-offscreen.png -Out $TEMP\compare-S1.png` 로 캔버스와 나란히 놓고 열어 봄.
  임시 시험 파일은 지웠다. offscreen 플랫폼에는 글꼴이 없어 글자가 네모로 나온다.

## 이번 세션(t-20261025-021735-4808) — 합치기 실패 고침
- 앞선 시도(t-20261025-005055-87f3, 커밋 c7c52f2)는 c5(타일)가 들어 있던 판 위에서 만들어졌고, c5 가 되돌려진 통합 브랜치에
  합치자 `GridView::setFailover` · `GridView::gridEditRequested` 가 없어 빌드가 깨졌다(검사 실패). 
- c7c52f2 의 이 카드 파일을 `git archive c7c52f2 <경로> | tar -x` 로 그대로 되살리고, 위 두 곳만 "있으면 쓰고 없으면 건너뛴다" 로
  바꿨다(DECISIONS 16): `live_screen.cpp` 의 `setGridFailover`(C++20 `requires`), `live_page.cpp` 의 `indexOfSignal` 검사 + 문자열 connect.
- 확인: 고치기 전 `scripts/check.ps1` → `live_page.cpp(209)` · `live_screen.cpp(104,190,290)` 컴파일 오류(위 두 API) 재현.
  고친 뒤 `cmake --build build/check --config Release --target nvr_client_screens_live_test nvr_client_app_test` 성공,
  `nvr_client_screens_live_test.exe` 19개 통과, `nvr_client_app_test.exe` 3개 통과. 전체 검사 `scripts/check.ps1` → exit 0, `100% tests passed, 0 tests failed out of 685`(perf 제외).
- c5 가 들어간 판과의 빌드는 이 세션에서 직접 돌려 보지 못했다(그 판이 지금 없다). 두 곳 모두 c5 API 이름 · 모양(c7c52f2 의
  부모 db1dbe3 의 grid_view.h)에 맞춰 두었다.

## 결정
`DECISIONS.md` 1–16(프리셋 5개 · 적용 방식 · 넘침 알림 · objectName 유지 · 위쪽 도구줄 · 분리 아이콘 직접 그림 · 이벤트 수신 판정 ·
스냅샷 없음 · 알람 연결 필드 · PTZ 계약 가정 · 상태 표시줄 출처 · 되돌리기 방식 · focusCamera · Ctrl+E · 타임라인 배율).

## 서버 필요(카드 보고에 옮김)
- `GET /api/v1/events/stream`(SSE event) · 이벤트 `data.alarm_id` · `GET /api/v1/events/{id}/snapshot`
- `GET|POST /api/v1/cameras/{id}/ptz`
- `GET /api/v1/system/health` 에 connected · 볼륨 사용률 · 예상 보존 · 복제 지연

## 기반 쪽에 필요한 변경(이 카드는 못 고침)
- `res/icons/` 에 분리 아이콘(Phosphor) 추가 → `detachGlyph` 대신 themedIcon.
- (선택) `LayoutModel::setGrid` — 프리셋 적용을 한 번의 gridChanged 로.
- (선택) SessionManager 가 SSE 연결 상태를 공개하면 "수신 중단" 을 SSE 기준으로.

## 남은 일
- 헤디드 E2E(`scripts/e2e.ps1 -Scenario "apps/nvr-client/e2e/scenarios/s1-live-*.json"`)를 돌려 data/e2e/compare/*-S1.png 를 만들고
  열어 본다. 이번에는 돌리지 않았다: e2e 프리셋 전체 빌드가 따로 필요하고, 데모 서버 · 더미 카메라(.dev/run-demo.ps1)와 실제
  마우스를 써서 본 체크아웃에서 돌고 있는 데모 · 다른 작업과 겹칠 수 있다. 대신 offscreen 으로 그린 조립 화면을 캔버스와
  나란히 보고 차이를 보고에 적었다(아래).

## 캔버스와 비교한 차이(offscreen 그림 기준)
- 같음: 창 폭 전체 도구줄(프리셋 5개 · 편집 · 순환 · 분리 · ? · 오른쪽 검색 · 명령) · 탭 줄 + [+] · 4×4 병합 그리드 · 오른쪽 열
  (실시간 이벤트 머리 · 미확인 칩 · 심각도 막대 · [확인] · 알람 칩, 아래 PTZ) · 상태 표시줄 항목.
- 다름: ① 캔버스에 없는 아래 타임라인 패널이 있다(카드 목표에 있음) — 그만큼 그리드가 낮다. ② 탭에 닫기(✕) 단추가 보인다(캔버스엔
  없음, 카드 목표 "닫기"). ③ 상태 표시줄 항목이 오른쪽에 모인다(QStatusBar 의 영구 항목 — 캔버스는 왼쪽부터). 저장 사용률 · 복제 지연은
  서버 값이 없어 없다. ④ 카메라 트리(c4) · 타일 영상(c5 · 실서버)은 이 그림에 없다. ⑤ PTZ 는 서버에 없어 '서버 준비 중' 카드.
  ⑥ offscreen 글꼴(네모)이 넓어 이벤트 행의 [확인] 이 오른쪽 끝에 붙는다 — 실제 글꼴에서는 다시 봐야 한다(헤디드 E2E).
