# S3 분리 창 · 멀티 모니터 — 대조 기록

## 1. 기준

- 보드: `MultiMonitor.dc.html`(canvas.json "S3 분리 창 · 멀티 모니터", 메모 `n_s3`) · 캔버스 1440×900 · 배율 1(클라이언트 PNG 해상도에서 읽음)
- 문서: 설계 문서 S3 표(S3-01 ~ S3-06) · 공통 규칙 · 화면 상태 6종 · SB7 / 디자인 시스템 토큰 · 버튼 3종 · 상태 기호(3절 · 7절)
- 카드: `s3-multimon` · 화면 폴더 `apps/nvr-client/src/screens/multimonitor` · 브랜치 `cs/s3-multimon`(client-batch 위)
- 클라이언트 그림: `QT_QPA_PLATFORM=offscreen` 시험 `MultiMonitorFidelity.GrabsCanvasInitialState` 가 캔버스 처음 상태(모니터 2/3 연결 ·
  w2 주차장 · w3 야간 순찰 못 찾음 · 알람 모니터 2 · 고른 모니터 1 · 메인 창 기억 = 모니터 1)를 가짜 화면 목록 · 가짜 레이아웃 저장소로
  1440×900 에 띄워 `data/e2e/fidelity/s3-multimon.png`(라이트 `-light.png`)로 남긴다(`data/` 는 저장소 밖).
  `scripts/e2e-compare.ps1 -Board MultiMonitor -Client data/e2e/fidelity/s3-multimon.png -Scale 1 -Out docs/designs/fidelity/img/s3-multimon/…`

## 2. 요소 대조표

| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S3(머리) | 창 배치 · 모니터 n/m 연결 · 창 n · ? · 저장 상태 · ? · [식별] · [기억 지우기] · [닫기] | 있음 | 같음(도구줄 tb) | 36 | 같음 | tb · ln · tx2 칩 | 저장 상태 ✓ check-circle-fill / ⚠ warning / ⟳ arrows-clockwise + 글자 | "S3 분리 창 · 멀티 모니터" | 고침 | `S3-head` · `S3-head-monitors` · `S3-head-windows` · `S3-06-save` · `S3-01-identify`(checkable, 켜짐 acb · act) · `S3-06-forget` 고스트 · `S3-close` 보조. 칩 모서리 r-xl · 좌우 kBadgePadX |
| S3-06 확인 줄 | alertdialog · ⚠ 창 n개의 기억한 모니터를 지울까요? · 다음 실행부터 … · [취소] · [지우기] | 있음 | 머리 아래 | 줄 | 같음(창 n = 머리 칩 값) | bb · bl · rect | ⚠ warning + 글자 | — | 고침 | `S3-06-confirm`(접근 역할 AlertMessage · 이름 "모니터 기억 지우기 확인") · 나타나면 포커스 [취소] · Esc = 취소 |
| S3-04 옮김 알림 | ⚠ 분리 창 n개를 주 모니터로 옮김 · 이름 · 모니터 n 없음 · [자세히] | 있음 | 같음 | 줄 · [자세히] 24 작은 보조 | 같음 | wb · wl · evt | ⚠ warning + 글자 | (S3-02 도움말에 복원 순서) | 고침 | `S3-04` · `S3-04-text` · `S3-04-detail` |
| S3-01 배치도 | 상자(번호 · 이름 · 주/⚑ 알람 · 해상도 · 화면 · 창 상자 · ● 연결 · 창 n / ○ 연결 안 됨) · 점선 = 없는 모니터 · 빗금 | 있음 | 같음 | 높이 400 | 같음 | rs · pn · ln3 · ac(고름) · ev(점선) · hatch1/2 · acb 창 상자 | ⚑ flag-fill · ● 점 · ○ circle + 글자 | "S3-01 모니터 배치도" | 고침 | `S3-01-<n>` · `S3-01-win-*` · `S3-01-<n>-no`(식별 큰 번호) · 접근 이름 "모니터 n 이름 [연결 안 됨] [알람 모니터]" |
| S3-01 오른쪽 정보 | 모니터 n · 이름 · 상태 / 시리얼 / 해상도 / 창 | 있음 | 오른쪽 패널 위 | 패널 320~360 | 같음 | pn · okt / evt | ● / ○ + 글자 | — | 같음 | `S3-01-detail-*` |
| S3-02 창 목록 | 창 · 내용 · 기억한 모니터(mono) · 모드 · 결과 | 있음 | 배치도 아래 | 열 = 내용 맞춤 | 같음(순환이면 "· 순환") | pn · tb 머리 · ln 줄 선 · ⚠ 줄 wb | ✓ check-circle-fill okt / ⚠ warning evt 600 + 글자 | "S3-02 창 목록 · S3-04 복원 순서" | 고침 | `S3-02` · `S3-02-table`. 메인 줄 = 지난 실행을 끝낸 모니터(client.ini) 와 비교 |
| S3-05 역할 | 역할 ? · 세그먼트 [일반 / 알람 모니터] · ⚠ 연결 안 됨 · 지금은 주 창 팝업으로 뜸 | 있음 | 오른쪽 정보 아래 | 세그먼트 r-md | 같음 | bg · ln2 · acb · act · evt | ⚠ warning + 글자 | "S3-05 모니터 역할 · 알람 모니터" | 고침(새로 만듦) | `S3-05-seg` · `S3-05-normal` · `S3-05-alarm` · `S3-05-fallback` |
| S3-03 탭 메뉴 | 새 창으로 분리 · 모니터 N 로 보내기(탭이 있는 모니터 제외, 연결 안 됨 흐림) · 보낸 뒤 전체 화면 ✓ · 이름 바꾸기 · 그리드 편집 · 순환에서 빼기 | 있음 | 오른쪽 패널 아래 | 항목 26 · r-sm | 같음 | tb · ln3 · acb/act(다음 모니터) · tx4(흐림) | 메뉴 ✓ check + 글자 | "S3-03 탭 오른쪽 클릭" | 고침 | `S3-03-*` · 툴팁 "다음 모니터로 (Ctrl+Shift+Right)" · 흐린 항목 툴팁에 이유 |

## 3. 화면 상태 대조표

캔버스에는 '상태 보기' 버튼이 없다(처음 상태 하나). 아래는 설계 문서 공통 규칙의 6종을 이 화면에 맞춘 것.

| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 시험 |
|---|---|---|---|---|
| 불러오는 중 | 해당 없음 — 모니터 · 창 목록은 이 PC 의 값이라 바로 그린다 | — | 같음 | |
| 빈 상태 | 분리 창 없음 | 규칙대로 | 고침 | `S3-02-empty` "분리 창 없음 · 탭을 다른 모니터로 보내면 여기에 나옵니다" + [새 창으로 분리] · [기억 지우기] 비활성 + 툴팁 · `screenState=empty` (`EmptyStateOffersDetach`) |
| 오류 | 화면 목록이 빔 | 규칙대로 | 고침 | `S3-01-error` "⚠ 모니터 정보를 읽지 못함" + [다시 시도] · 직전 배치도 · 창 목록을 흐리게 유지(`stale`) · `screenState=error` (`ErrorStateKeepsDimmedValuesAndRetries`) |
| 권한 없음 | 해당 없음 — 자기 화면 구성(PRD 권한 표에 레이아웃 권한 없음) | — | 같음 | |
| 서버 전환 중 | `setServerSwitching(true)`(세션 Reconnecting) | 규칙대로 | 고침 | "⟳ 서버 전환 중 · 변경 잠김" · 역할 · 기억 지우기 · 보내기 · 분리 비활성 + 툴팁, 식별 · 고르기는 그대로 · 끝나면 못 올린 변경을 다시 보냄 (`ServerSwitchLocksChangesAndResends`) |
| 저장 실패 | 가짜 저장소 `is_online=false` | 규칙대로 | 고침 | "⚠ 저장 안 됨 · 이 PC 에 임시 기억"(evt 600) + [다시 시도] `S3-06-retry` · [버리기] `S3-06-discard`(마지막으로 저장된 배치로) · 409 병합 뒤 "✓ 다른 PC 의 변경을 합침" (`SaveFailureShowsWarningAndRetry` · `SaveFailureDiscardRestoresSavedArrangement`) |

위험 동작: 이 화면에는 위험 동작 목록의 동작이 없다. [기억 지우기] 는 캔버스대로 확인 줄(영향 = 창 n개 · 결과 문장)을 거친다.

### 핸들러 대조(DCLogic)

| 핸들러 | 캔버스 상태 전환 | 구현 | 구현 여부 | 시험 |
|---|---|---|---|---|
| `setTheme` | theme | AppBar(공용) | 공용 | — |
| `m.pick` | sel = m.id → 오른쪽 정보 | `MonitorBox` 누르기 · Space/Enter → `selectMonitor` | ✓ | `PickMonitorShowsDetail` |
| `pickMon3` | 옮김 알림 [자세히] → sel = 없는 모니터 | `S3-04-detail` → `selectMonitor(moved_monitor_)` | ✓ | `MovedBannerDetailPicksMissingMonitor` |
| `setNormal` | alarm == sel 이면 alarm = '' | `S3-05-normal` → `setAlarmRole(false)` | ✓ | `AlarmRoleOneMonitorAndFallback` |
| `setAlarm` | alarm = sel(한 대만) | `S3-05-alarm` → `setAlarmRole(true)` → `WindowActions::setAlarmMonitor` → client.ini | ✓ | `AlarmRoleOneMonitorAndFallback` |
| `alarmFallback` | alarm == sel && !on → 안내 | `S3-05-fallback` | ✓ | `AlarmRoleOneMonitorAndFallback` |
| `toggleIdentify` | identify 반전 · 연결된 상자에 큰 번호 | `S3-01-identify`(checkable) · 상자 번호 + 실제 모니터 번호 창 | ✓ | `IdentifyToggles` |
| `toggleFull` | full 반전 · ✓ 보임 | `S3-03-fullscreen` ↔ `window.send.fullscreen` | ✓ | `TabMenuFullscreenToggleAndItems` |
| `askForget` | forget = true(확인 줄) | `S3-06-forget` → `requestForget`(포커스 [취소]) | ✓ | `ForgetConfirmCancelAndDo` |
| `cancelForget` | forget = false | `S3-06-cancel` · Esc | ✓ | `ForgetConfirmCancelAndDo` |
| `doForget` | forget = false · forgotten → "✓ 기억 지움 · 다음 실행부터" | `S3-06-yes` → `forgetScreens` + 메인 창 기억 지움 · 저장 상태 글자 | ✓ | `ForgetConfirmCancelAndDo` |
| 닫기 링크 | Main 으로 | `S3-close` · Esc | ✓ | `OpensByIntentAndShortcutShowsMapAndRows` |

## 4. 남긴 차이와 이유

| 요소 ID | 차이 | 이유 |
|---|---|---|
| S3-01 | 상자 위치 · 크기: 모니터 1 상자가 캔버스보다 오른쪽 · 작고 모니터 3 상자가 크다 | 캔버스는 손으로 둔 도식, 구현은 Windows 디스플레이 좌표 비율 그대로(S3-01 규칙 "Windows 디스플레이 설정의 위치 그대로") |
| S3-02 | 메인 "최대화" · w2 "전체 화면" 대신 "창 모드" | 가짜 데이터 — 오프스크린 플랫폼은 최대화 · 전체 화면 창을 만들지 않는다(실제 창에서는 그대로 나온다) |
| S3-03 | 캔버스의 "모니터 2 로 보내기" 강조 | 구현은 Ctrl+Shift+→ 가 보내는 "다음 모니터" 항목을 acb · act 로 둔다 — 캔버스와 같은 모양, 뜻을 고정 |
| S3-01 · S3-03 | ● 점 · 메뉴 ✓ check 는 화면 안에서 그린 그림 | 공용 부품 — res/icons 에 `dot` · `check` 아이콘 없음(같은 256 격자 · 16 선 규칙으로 그림). 나머지 ✓ ⚠ ⚑ ○ ⟳ 는 공용 아이콘 |
| S3(머리) | 도움말 "열기: 창 메뉴 › 창 배치" | 공용 부품 — AppBar 의 "창" 메뉴에 "창 배치" 항목이 아직 없다. 단축키 Ctrl+Shift+W · 의도 `monitors.arrange` 로 연다 |
| S3-05 | 알람 화면을 지정 모니터에 띄우는 쪽 | S16 카드 몫 — `loadAlarmMonitor()` 를 읽는다 |
| SB7 E2E | 분리 → 재시작 복원 → 모니터 없음 단계 | 공용 부품 — 헤디드 드라이버가 분리 창을 닫지 못한다(분리 창 objectName · 닫기 명령 없음). 단일 모니터 E2E PC 에서 다른 모니터로 보내기 불가. 이 단계들은 오프스크린 단위 시험(가짜 화면 목록)으로 확인 |

## 5. 전후 이미지

- `img/s3-multimon/MultiMonitor-base-before.png` — 고치기 전(10-25 22:47, client-batch 이전 AppBar)
- `img/s3-multimon/MultiMonitor-base-after.png` — 고친 뒤(다크)
- `img/s3-multimon/MultiMonitor-light-after.png` — 고친 뒤(라이트, 캔버스 `{"theme":"light"}`)

## 6. 다룬 SB 흐름 · 시나리오(헤디드 — 이 카드에서는 돌리지 않음)

- SB7 — `apps/nvr-client/e2e/scenarios/s3-sb7-multimonitor.json`: Ctrl+Shift+W → 칩 · 저장 상태 → 빈 상태 · [기억 지우기] 꺼짐 → 고르기 · 역할 기본 → 탭 메뉴 → 식별 → 비교 → Esc
- SB7 — `s3-arrange.json`: 열기 · 배치도 · 식별 · 닫기(조건 대기로 고침)
- SB2 · SB7 — `s3-tab-menu.json`: 탭 메뉴 · 탭이 있는 모니터 항목 없음 · 빈 상태 · 보낸 뒤 전체 화면
- SB8 — `s3-alarm-role.json`: S3-05 역할 지정 · 풀기 · 저장 상태 · 식별(알람 컷 준비)
