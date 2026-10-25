# S20 감사 로그 · 대장 조회 — 와이어프레임 대조표

- 카드: `s20-audit` · 화면 폴더 `apps/nvr-client/src/screens/audit`(설정 페이지 `audit`, 묶음 "관리", 의도 `audit.open`)
- 기준: `docs/designs/wireframes/Audit.dc.html`(모양 + DCLogic) · canvas.json 메모 `n_s20` · 스토리보드 문서 S20 표(S20-01 ~ S20-04) · 디자인 시스템 · PRD R8.11 · R8.12(감사 API)
- 서버 계약: `GET /api/v1/audit?from&to&user&category&action&limit`(조회 자체도 감사됨) · `POST /api/v1/audit/verify {from_seq?, to_seq?}` → `{ok, rows, first_seq, last_seq, first_bad_seq, anchor}` · `GET /api/v1/audit/export`(CSV + `X-Content-SHA256` · `X-NVR-Audit-Checkpoint`). 서버(`routes_audit.cpp`)에 이미 있다. 대장은 PRD 대로 "감사 행에서 만든 읽기 전용 보기" — 클라이언트가 감사 행을 묶어 만든다(`audit_logic.cpp`).
- 대조 그림: `QT_QPA_PLATFORM=offscreen` 시험 `AuditFidelity.GrabsCanvasInitialState` 가 캔버스 처음 상태(감사 로그 11행 · 첫 행 고름 · ✓ 체인 검증 통과 · 48,213행 · 14:30 검증 · 감사자 jung.audit 로그인)를 가짜 감사 서버(`tests/screens_audit/audit_fixture.h` — 로그인 · SSE 길 포함, 실제 `SessionManager` 로 로그인)로 1440×900 에 띄워 `data/e2e/fidelity/s20-audit.png`(라이트 `-light.png`)로 남긴다. 위 72px 는 공용 AppBar 자리(ch 띠).
  `scripts/e2e-compare.ps1 -Board Audit -Client data/e2e/fidelity/s20-audit.png` → `data/e2e/fidelity/s20-audit-compare-before.png`(고치기 전 = 빈 `installAudit`) · `s20-audit-compare-after.png`(첫 구현) · `s20-audit-compare-fix.png`(검토 차이를 고친 뒤 — 표 11행의 분류 · 행위 · 결과 · 사유 글이 캔버스와 글자까지 같고, 감사자 이름 · ✕ 기호 · 상세 7줄 · 고른 행 sel 바탕만). `data/` 는 저장소에 넣지 않는다.

## 요소 대조

| 요소 ID | 캔버스 | 구현(objectName) | 상태 |
|---|---|---|---|
| 머리 | 감사(15/600) · 조회 전용 칩 · "jung.audit · 감사자" · ? · 탭 세그먼트 4개 | `S20-head` · `S20-title` · `S20-badge` · `S20-who` · HelpButton(nvrId `S20-help`) · `S20-tabs` · `S20-tab-log/view/exp/del` | 새로 만듦. 감사자 이름 = 로그인 사용자 + " · 감사자"(audit.view 를 가진 사람이 감사자 — 권한 코드 글은 보이지 않음). 권한이 없으면 이름도 숨김 (`AuditorSessionShowsNameAndEnablesTabs` · `SysadminSessionIsSeparated`) |
| S20-01 조건 줄 | 기간(mono 210) · 사용자 · 분류(전체 · 인증 · 권한 · 설정 · 영상 · 반출 · 파기 · 시스템) · [실패 · 반려만](켜지면 acb/ac/act 600) | `S20-01-period` · `S20-01-user` · `S20-01-category` · `S20-01-fail`(checkable) | 새로 만듦. 기간 = 오늘까지 7일, 틀린 글은 칸 오류 + 툴팁. 사용자 목록은 받은 행의 이름 |
| S20-02 검증 | "✓ 체인 검증 통과"(okt 600) + "48,213행 · 14:30 검증"(mono) / "○ 검증 중…" + "31,200 / 48,213"(role=status) / ✕ 체인 끊김 + 처음 어긋난 행 · ? · [지금 검증] · [CSV 내려받기] | `S20-02-status` · `S20-02-sub` · ?(nvrId `S20-02-help`) · `S20-02-verify` · `S20-02-csv` · `S20-02-csv-state` | 새로 만듦. 처음 상태는 서버 마지막 `audit.verify` 행에서(나눠 한 검증은 이어진 구간 행을 합쳐 봄). 검증 중 진행 "n / N" — 아는 마지막 행 번호까지 2만 행씩 `POST {from_seq, to_seq}`(계약)로 차례로 검증하며 올림. 상태 글이 바뀌면 접근성 이름 + 이름 바뀜 알림(role=status 대신). 앵커 불일치 · 요청 실패 상태 더함 |
| S20-01 표 | 제목 · n건 · ? / 7열(탭별) · 결과 열 의미 색 · 흐림/고정폭 열 · 고른 행 sel 바탕 | `S20-01-title` · `S20-01-count` · ?(nvrId `S20-01-help`, 탭마다 제목 · 안내 바꿈) · `S20-01-card` · `S20-01-table` | 새로 만듦. 열 모양은 캔버스 styles 그대로, 고른 행 = sel 바탕만(왼쪽 막대 없음), 고른 행에서도 결과 색 유지(화면 대리자). ✓ ✕ 기호는 기호 글꼴(Segoe UI Symbol)을 대체 목록 끝에 둬 상자로 그려지지 않는다. 판 높이 = 행만큼. 감사 로그 11행은 캔버스 글과 글자까지 같다(`LogRowsMatchCanvasColumns`) — 행위 · 사유 글은 detail(바뀐 필드 이전→이후 · 형식 · 노드 · 파일/DEK 수)에서 만든다 |
| S20-01 빈 상태 | "조건에 맞는 기록이 없습니다" · "기간 · 사용자 · 분류를 넓혀 보세요" · [필터 풀기] | `S20-01-empty` · `S20-01-empty-title` · `S20-01-clear` | 새로 만듦 |
| S20-03 기록 상세 | 기록 상세 · ? / 열 이름 76 · 값(열 7개) / 사슬: 행 번호 · 이전 해시 · 이 행 HMAC · 검증 ✓ 일치 / "행을 고르면 상세가 보입니다" | `S20-03` · `S20-03-k-n` · `S20-03-v-n` · `S20-03-seq` · `S20-03-prev` · `S20-03-self` · `S20-03-verify` · `S20-03-none` | 새로 만듦. 상세 = 캔버스처럼 열 7개 · 표와 같은 글(전체 시각 · 행위 코드 · detail 원문은 값의 툴팁으로만). 검증 칸은 마지막 검증 범위로 판정(✓ 일치 · ✕ 불일치 · — 검증 전) |
| S20-04 처리 안내 | 처리는 운영 화면에서 · 안내 · "S5 내보내기 · S23 녹화 다운로드 · S21 증거 보존"(mono 11.5) | `S20-04` · `S20-04-where` | 새로 만듦. 이 화면에 고치거나 처리하는 버튼 없음(시험) |

## 핸들러 대조(DCLogic)

| 핸들러 | 캔버스 상태 전환 | 구현 | 구현 여부 | 시험 |
|---|---|---|---|---|
| `setTheme` | theme | AppBar(공용) | 공용 | — |
| `t.pick` | tab = k · sel = 0 | `S20-tab-*` → `setTab` — 탭 · 제목 · ? · 열 바꿈, 대장은 서버 분류(view · export · retention)로 다시 조회, 분류 콤보 잠김 | ✓ | `TabPickSwitchesLedger` |
| `r.pick` | sel = i → 행 강조 · 상세 · 사슬 | 표 현재 행 → `selectRow`(거르기 전 번호) | ✓ | `RowPickShowsDetailAndChain` · `LoadsCanvasInitialState` |
| `toggleFail` | fail 반전 · 실패/반려(✕) 행만 · "n건 · 실패 · 반려만" · 고른 행이 걸러지면 noSel | `S20-01-fail` → `toggleFail` | ✓ | `ToggleFailFiltersRowsAndDetail` |
| `toggleFail`(빈 상태 [필터 풀기]) | fail 반전 | `S20-01-clear` → `clearFilters`(실패 · 반려만 · 기간(기본 7일) · 사용자 · 분류를 풀고 다시 조회 — 안내 글 "기간 · 사용자 · 분류를 넓혀 보세요" 그대로) | ✓(넓힘 — 캔버스는 fail 만 반전) | `EmptyStateClearsFilters` |
| `verify` | run 이면 무시 · verify = run("31,200 / 48,213") → done("방금 검증") | `S20-02-verify` → `verify` — 검증 중 버튼 잠김 · 진행 n / N(구간마다), 응답으로 통과 / 끊김(처음 어긋난 행) / 앵커 불일치 / 요청 실패 | ✓ | `VerifyRunsThenPasses`(진행 "0 / 48,213" → "20,000 / 48,213" · 구간 3번) · `VerifyBrokenMarksRowsAfterFirstBad` · `VerifyRequestFailureShowsCause` · `VerifyChunksMergeAndProgress` |
| [CSV 내려받기] | (핸들러 없음) | `downloadCsv` — 저장 위치 → GET export(같은 조건) → SHA-256 대조 → CSV + `.sig`(해시 · 체크포인트 · 조건) · 불일치면 저장 안 함 | ✓ | `CsvDownloadWritesFileAndSig` · `CsvHashMismatchIsNotSaved` · `CsvCancelledPickDoesNothing` |
| 기간 · 사용자 · 분류 | (정적) | `setPeriod` · 콤보 activated → 서버 조건으로 다시 조회 | ✓ | `PeriodEditReloadsAndRejectsBadText` · `CategoryFilterQueriesServer` · `EmptyStateClearsFilters` |

## 화면 상태 6종

| 상태 | 구현 |
|---|---|
| 불러오는 중 | 처음 = ScreenState Loading, 다시 조회 = 내용 유지 + "불러오는 중…"(`LoadingFirst`) |
| 빈 상태 | `S20-01-empty`(screenState=empty) + [필터 풀기] (`EmptyStateClearsFilters`) |
| 오류 | ScreenState Error + [다시 시도] → 다시 조회 (`ErrorThenRetry`). 검증 · CSV 실패는 그 자리 ✕ 글자(토스트 아님) |
| 권한 없음 | 로그인 정보에 audit.view 가 없거나 403 → 권한 없음 카드만 · 이름 숨김 · 탭 잠김 · [지금 검증] · [CSV] 비활성 + "권한: audit.view 필요" · 조회 요청도 하지 않음. audit.view 가 없으면 설정 목록(메뉴)에 없고 주소(audit.open)로 열면 권한 없음 카드 (`ForbiddenIsNoPermissionCard` · `SysadminSessionIsSeparated` · `AuditInstall.RegistersSettingsPageAndIntent` · `AuditInstall.AuditorLoginAddsSettingsPage`) |
| 서버 전환 중 | 세션 Reconnecting → `S20-failover` 띠("⟳ 서버 전환 중 · 조회 · 검증 · 내려받기 보류") · 검증 · CSV 잠김 + 툴팁, sessionRestored 뒤 띠가 사라지고 다시 조회 — 실제 SessionManager 를 가짜 서버로 로그인시킨 뒤 `reportConnectionLost` + 재로그인 503 으로 Reconnecting 을 붙잡아 시험 (`FailoverBandLocksActionsThenReloads`) |
| 저장 실패 | 해당 없음(조회 전용). 내려받기 실패 · 해시 불일치는 `S20-02-csv-state` ✕ |
| 서버 준비 중 | 404 · 405 · 501 → 필요한 엔드포인트 목록 카드 (`MissingEndpointIsServerPending`) |

위험 동작: 이 화면에는 없다(조회 · 검증 · 내려받기만 — 고치거나 처리하는 동작 없음, S20-04).

## 남은 차이

- AppBar(앱 이름 · crumb "관리 › 감사" · 메뉴 · 작업 공간 · 리소스 배지)는 공용 — 대조 그림 위 72px 는 빈 띠.
- 표 행 높이 28(디자인 시스템 · DataTable) — 캔버스는 행 안 버튼 때문에 약 32.
- 본문 글꼴이 맑은 고딕(공용 테마 결정)이라 캔버스(Pretendard)보다 넓다 — 사용자 · 분류 · 결과 · 행위 열을 넓혔고, 마지막 열(사유 · 세부)의 긴 글은 말줄임(툴팁에 전체).
- 가짜 데이터의 분류는 캔버스 글에 맞췄다(PTZ 제어 = 영상 · 사용자 잠금 해제 = 권한 · 장애 조치 = 시스템). 실제 서버는 PRD 감사 이벤트 카탈로그 분류(ptz.session = security · auth.unlock_account = auth · cluster.failover = config)를 보내므로 실서버에서는 그 행의 분류 글이 캔버스와 다르다 — 화면은 서버 분류를 그대로 보인다.
- 행위 · 사유 글 일부는 detail 필드를 읽는다(`field` · `from` · `to` · `format` · `from_node` · `to_node` · `files` · `deks`). 서버가 싣지 않으면 행위 이름(예: "카메라 설정 변경") · 사유 코드의 우리말로 보인다.
- [지금 검증]은 구간마다 서버가 `audit.verify` 감사 행을 남긴다(4만 8천 행 = 3행). 화면은 이어진 구간 행을 합쳐 마지막 검증으로 보인다.
- 사슬 해시 값(이전 해시 · 이 행 HMAC)은 캔버스의 가짜 값과 다르다(가짜 서버의 가짜 HMAC).
- 대장 열 값 일부는 서버가 감사 detail 에 아직 싣지 않는 필드(시청 시간 `watched_s` · 경로 `via` · 반출 `job` · `cameras` · `format` · 파기 `day` · `files`)를 계약대로 읽는다 — 서버가 싣지 않으면 "—". 열람 요구(request.*) 행은 2단계라 반출 대장에 아직 묶지 않는다.
- 문서 요소 ID 차이: 캔버스 탭 도움말 제목은 "S20-03 열람/반출/파기 대장", 스토리보드 문서 표는 S20-03 = 기록 상세. objectName 은 문서 표(S20-03 = 기록 상세 · 대장 탭은 S20-01 의 탭)를 따르고 ? 제목은 캔버스 글 그대로.
- "audit.view 가 없으면 메뉴에 나오지 않는다" — 설정 목록에는 audit.view 세션이 로그인할 때 처음 넣는다(`installAudit`). 목록에서 다시 빼는 공용 API 가 없어, 감사자가 로그아웃한 뒤 같은 창에서 다른 사용자가 로그인하면 항목이 남는다(열면 권한 없음 카드) — 공용 요청 `MainWindow::setSettingsPageVisible`(또는 `removeSettingsPage`). 주소(audit.open)로 열면 항목을 넣고 권한 없음 카드를 보인다.
- E2E: 감사자 흐름 `e2e/scenarios-auditor/s20-audit.json` 은 기본 폴더(`scenarios/`) 밖이다 — e2e.ps1 이 `${user}`(데모 시스템관리자)만 주고 데모 데이터에 감사자가 없어 그대로는 돌지 않는다. 공용 요청: e2e.ps1 변수 `${auditor_user}` · `${auditor_password}` + 데모 시드에 감사자(jung.audit). 들어오면 `-Scenario "apps/nvr-client/e2e/scenarios-auditor/*.json"`. 기본 폴더의 `s20-audit-sod.json`(시스템관리자 → 권한 없음 카드)은 그대로 돈다. 두 시나리오 모두 고정 대기(pause)를 없애고 조건 대기 · 기대값만 쓴다. 같은 핸들러 · 감사자 이름 · 직무 분리 · 서버 전환은 offscreen 시험이 늘 본다.
- 정기 점검(`/api/v1/audit/inspections`) · 감사 용량(`/audit/capacity`)은 캔버스 v39 에 없어 넣지 않았다(스토리보드 문서 540행 — 다음 캔버스 판).
