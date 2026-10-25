# S3 분리 창 · 멀티 모니터 — 와이어프레임 대조표

- 카드: `s3-multimon` · 화면 폴더 `apps/nvr-client/src/screens/multimonitor`
- 기준: `docs/designs/wireframes/MultiMonitor.dc.html`(모양 + DCLogic) · canvas.json 메모 `n_s3` · 스토리보드 문서 S3 표(S3-01 ~ S3-06) · 디자인 시스템
- 대조 그림: `QT_QPA_PLATFORM=offscreen` 시험 `MultiMonitorFidelity.GrabsCanvasInitialState` 가 캔버스 처음 상태(모니터 2/3 연결 · w2 주차장 · w3 야간 순찰 못 찾음 · 알람 모니터 2 · 고른 모니터 1)를 가짜 화면 목록 · 가짜 레이아웃 저장소로 1440×900 에 띄워 `data/e2e/fidelity/s3-multimon.png`(라이트 `-light.png`)로 남긴다.
  `scripts/e2e-compare.ps1 -Board MultiMonitor -Client data/e2e/fidelity/s3-multimon.png` → `data/e2e/fidelity/compare-before.png`(고치기 전) · `compare-after.png`(고친 뒤). `data/` 는 저장소에 넣지 않는다.

## 요소 대조

| 요소 ID | 캔버스 | 구현(objectName) | 상태 |
|---|---|---|---|
| 머리 | 창 배치 · 모니터 n/m 연결 · 창 n · ? · 저장 상태 · ? · [식별](아이콘) · [기억 지우기] 고스트 · [닫기] | `S3-head` · `S3-head-monitors` · `S3-head-windows` · `S3-06-save` · `S3-01-identify` · `S3-06-forget` · `S3-close` | 같음. 식별 아이콘은 캔버스 svg 를 토큰 색(꺼짐 tx · 켜짐 act)으로 직접 그림 |
| ? 도움말 제목 | "S3 …" · "S3-06 …" · "S3-01 …" · "S3-02 … · S3-04 …" · "S3-05 …" · "S3-03 …" | HelpButton 6개 | 고침(요소 ID 를 제목에) |
| S3-06 확인 줄 | alertdialog · ⚠ 창 n개의 기억한 모니터를 지울까요? · 다음 실행부터 … · [취소] 보조 · [지우기] 주 | `S3-06-confirm` · `S3-06-cancel` · `S3-06-yes` | 같음. Esc = 취소 |
| S3-04 옮김 알림 | ⚠ 분리 창 n개를 주 모니터로 옮김 · 이름 · 모니터 n 없음 · [자세히] 작은 버튼 | `S3-04` · `S3-04-text` · `S3-04-detail` | 고침([자세히] 24px 작은 보조) |
| S3-01 배치도 | 높이 400 · 상자(번호 · 이름 · 주/⚑ 알람 · 해상도 · 화면 · 창 상자 · ● 연결 · 창 n / ○ 연결 안 됨) · 점선 = 없는 모니터 · 빗금 | `S3-01` · `S3-01-<n>` · `S3-01-win-*` · `S3-01-<n>-no` | 고침(최대 높이 400 · ⚑ 알람 표시 evt · 접근 이름 "알람 모니터") |
| S3-02 창 목록 | 창 · 내용 · 기억한 모니터(mono) · 모드 · 결과(✓ okt / ⚠ evt 600 + wb 줄) | `S3-02` · `S3-02-table` | 고침(순환 중인 탭은 내용에 "· 순환") |
| 오른쪽 정보 | 모니터 n · 이름 · 상태 / 시리얼 / 해상도 / 창 | `S3-01-detail-*` | 같음 |
| S3-05 역할 | 역할 ? · 세그먼트 [일반 / 알람 모니터] · ⚠ 연결 안 됨 · 지금은 주 창 팝업으로 뜸 | `S3-05-seg` · `S3-05-normal` · `S3-05-alarm` · `S3-05-fallback` | **새로 만듦**(없던 요소) |
| S3-03 탭 메뉴 | 새 창으로 분리 · 모니터 N 로 보내기(탭이 있는 모니터 제외, 연결 안 됨은 흐림) · 보낸 뒤 전체 화면 ✓ · 이름 바꾸기 · 그리드 편집 · 순환에서 빼기 | `S3-03-*` | 고침(탭이 있는 모니터 항목 뺌 · 다음 모니터 툴팁 "다음 모니터로 (Ctrl+Shift+Right)" · 흐린 항목 툴팁에 이유) |

## 핸들러 대조(DCLogic)

| 핸들러 | 캔버스 상태 전환 | 구현 | 구현 여부 | 시험 |
|---|---|---|---|---|
| `setTheme` | theme | AppBar(공용) | 공용 | — |
| `m.pick` | sel = m.id → 오른쪽 정보 | `MonitorBox` 누르기 · Space/Enter → `selectMonitor` | ✓ | `PickMonitorShowsDetail` |
| `pickMon3` | 옮김 알림 [자세히] → sel = 없는 모니터 | `S3-04-detail` → `selectMonitor(moved_monitor_)` | ✓ | `MovedBannerDetailPicksMissingMonitor` |
| `setNormal` | alarm == sel 이면 alarm = '' | `S3-05-normal` → `setAlarmRole(false)` | ✓(새로) | `AlarmRoleOneMonitorAndFallback` |
| `setAlarm` | alarm = sel(한 대만) | `S3-05-alarm` → `setAlarmRole(true)` → `WindowActions::setAlarmMonitor` → client.ini | ✓(새로) | `AlarmRoleOneMonitorAndFallback` |
| `alarmFallback` | alarm == sel && !on → 안내 | `S3-05-fallback` | ✓(새로) | `AlarmRoleOneMonitorAndFallback` |
| `toggleIdentify` | identify 반전 · 연결된 상자에 큰 번호 | `S3-01-identify`(checkable) · 상자 번호 + 실제 모니터 번호 창 | ✓ | `IdentifyToggles` |
| `toggleFull` | full 반전 · ✓ 보임 | `S3-03-fullscreen` ↔ `window.send.fullscreen` | ✓ | `TabMenuFullscreenToggleAndItems` |
| `askForget` | forget = true(확인 줄) | `S3-06-forget` → `requestForget` | ✓ | `ForgetConfirmCancelAndDo` |
| `cancelForget` | forget = false | `S3-06-cancel` · Esc | ✓ | `ForgetConfirmCancelAndDo` |
| `doForget` | forget = false · forgotten → "✓ 기억 지움 · 다음 실행부터" | `S3-06-yes` → `forgetScreens` · 저장 상태 글자(서버 저장이 없어도) | ✓(글자 고침) | `ForgetConfirmCancelAndDo` |
| 닫기 링크 | Main 으로 | `S3-close` · Esc | ✓ | 기존 `OpensByIntentAndShortcutShowsMapAndRows` |

## 화면 상태 6종

| 상태 | 구현 |
|---|---|
| 불러오는 중 | 해당 없음 — 모니터 · 창 목록은 이 PC 의 값이라 바로 그린다 |
| 빈 상태 | 분리 창 없음 → `S3-02-empty` "분리 창 없음 · 탭을 다른 모니터로 보내면 여기에 나옵니다" + [새 창으로 분리] · [기억 지우기] 비활성 + 툴팁 · `screenState=empty` (`EmptyStateOffersDetach`) |
| 오류 | 화면 목록이 비면 배치도에 원인 + 다음 행동 글자 · `screenState=error` |
| 권한 없음 | 해당 없음 — 자기 화면 구성(권한 대상 아님, PRD 권한 표에 레이아웃 권한 없음) |
| 서버 전환 중 | 저장 대기 = "저장 중…", 3초 넘게 못 올리면 저장 실패로 |
| 저장 실패 | "⚠ 저장 안 됨 · 이 PC 에 임시 기억"(evt 600) + [다시 시도] `S3-06-retry`(→ `LayoutSync::flush`) · 409 병합 뒤 "✓ 다른 PC 의 변경을 합침" (`SaveFailureShowsWarningAndRetry`) |

위험 동작: 이 화면에는 위험 동작 목록의 동작이 없다. [기억 지우기] 는 캔버스대로 확인 줄(영향 = 창 n개 · 결과 문장)을 거친다.

## 남은 차이

- AppBar · crumb("관제센터 A › 창 배치") · 메뉴 줄은 공용(AppBar) 모양 차이 — 공용 카드.
- 상태 기호(✓ ⚠ ⚑ ● ○)는 글자 글리프다. 디자인 시스템 3절은 SVG 아이콘(check-circle · warning · flag)을 요구 — warning · check-circle 아이콘이 공용 res/icons 에 들어오면 바꾼다. 오프스크린 대조 그림에서는 ✓ ⚠ ⚑ 가 글꼴 상자로 보인다(실제 Windows 창은 글꼴 대체로 그린다).
- 배치도 상자 위치 · 크기: 캔버스는 손으로 둔 도식, 구현은 Windows 디스플레이 좌표 비율 그대로(S3-01 규칙) — 모니터 3 상자가 캔버스보다 크다.
- 가짜 데이터 차이: 오프스크린은 최대화 · 전체 화면 창을 자기 화면에 두므로 메인 "최대화" · w2 "전체 화면" 대신 "창 모드". 메인 줄 결과는 "—"(메인 창 자리는 시리얼 복원 대상이 아니다).
- 탭 메뉴 부제는 "탭 오른쪽 클릭 · <활성 탭>" (캔버스는 aria-label 에 탭 이름) — 대상 탭을 보이려 유지. 캔버스의 "모니터 2 로 보내기" 강조는 가리킨 항목 표시(hover)라 정적 강조는 두지 않음.
- 메뉴 항목 높이 26(캔버스 약 29) · [식별] 아이콘과 글자 사이 간격이 좁다 — 앱 QSS(공용) 의 QPushButton 기본값.
- 도움말 "열기: 창 메뉴 › 창 배치" — "창" 메뉴 항목이 아직 없어(조립 시험 가정) 글은 "열기: 창 배치 (Ctrl+Shift+W)" 로 둔다.
- 알람 콘솔(S16)이 `loadAlarmMonitor()` 를 읽어 알람 화면을 그 모니터에 띄우는 쪽은 S16 카드 몫.

## E2E 시나리오

- `apps/nvr-client/e2e/scenarios/s3-arrange.json` — 열기 · 배치도 · 식별 · 닫기(기존).
- `apps/nvr-client/e2e/scenarios/s3-tab-menu.json` — 탭 메뉴: 탭이 있는 모니터 항목이 없음 · 빈 상태 · 보낸 뒤 전체 화면(고침).
- `apps/nvr-client/e2e/scenarios/s3-alarm-role.json` — S3-05 역할 지정 · 풀기 · 저장 상태 · 식별(SB8 알람 컷 준비 · SB7).
