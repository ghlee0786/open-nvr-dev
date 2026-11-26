# S12 사용자 · 권한 프로파일 — 대조 기록

## 1. 기준

- 보드: `Roles.dc.html`(canvas.json "S12 사용자 · 권한 프로파일") · 캔버스 1440×900 · 배율 1(offscreen grab 96 dpi)
- 문서: 설계 문서 "S12 사용자 · 권한"(S12-01 ~ S12-07) · 공통 규칙(색과 의미 · 권한 · 화면 상태 · 위험 동작) · E2E-S12-01 ~ 05 ·
  디자인 시스템 3절(상태 기호는 SVG 아이콘) · 4절(글자) · 버튼 3종
- 서버 계약: PRD R8.3 · R8.4(직무 분리 · 부여 상한 · 기본 프로파일 고정) · R8.5 · `GET/POST/PUT /users` · `POST /users/{id}/unlock` ·
  `POST /users/{id}/password-reset {password, reason}` · `GET/PUT /roles/{id}`
- 클라이언트: 브랜치 `cs/s12-roles` · 그림은 `tests/screens_roles/roles_grab_test.cpp`(NVR_GRAB_DIR 가 있을 때만 돈다 —
  메인 창 + AppBar 1440×900, 캔버스와 같은 가짜 데이터 `roles_canvas_data.h`, 처음 상태 = 최관제 선택 · 101호 라이브 거부 1건 저장 안 됨 ·
  미리보기 카메라 BulletCam1(캔버스 pvCam 4 — 화면이 스스로 고른다)). 글자를 그리려면 `QT_QPA_FONTDIR=C:\Windows\Fonts` 를 함께 준다
  (없으면 offscreen 글꼴이 네모)
- 비교: `scripts/e2e-compare.ps1 -Board Roles -Client roles-window.png` · 대화 상자는 캔버스만 `-State '{\"dlg\":\"save\"}'` ·
  `unlock` · `reset` · `temp` 로 그려 클라이언트 창 그림과 나란히 본다(Windows PowerShell 5.1 에서 다른 powershell 로 넘길 때는 `\"` 로 감싼다 —
  그냥 넘기면 따옴표가 빠져 상태가 무시된다)

## 2. 요소 대조표

| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S12 머리 | 제목 · ? · 알림 칩 · 저장 상태 · 되돌리기 · 저장 | 있음 | 같음 | 도구줄 | 15/600 | tb · ln | 알림 = check-circle 아이콘 + "적용됨 · …"(okt · ok 테두리) | "S12 사용자 · 권한" | 고침 | 깨끗하면 칩 · [되돌리기] 를 숨기고 흐린 [저장] 만(전엔 "✓ 저장됨" 칩 + 흐린 되돌리기). 칩 글리프 → SVG |
| S12-01 | 사용자 목록 머리 | 있음 | 같음 | 260 폭 | 사용자 · 수(tx3) | pn · ln | — | "S12-01 사용자" | 고침 | [추가](보조 · 작게) 더함 — 이름 · ID · 프로파일 · 임시 비밀번호(POST /users) |
| S12-01 | 사용자 행 | 있음 | 같음 | ≈60 | 이름 600 + ID mono 11 · 프로파일 tx2 11 · 상태 11 | sel + 왼쪽 3px ac | 잠김 = x-circle + "잠김 · n회 실패 HH:MM"(rect, 잠긴 시각) · 만료 임박 = warning + "계정 만료 MM-DD"(evt) · 강제 변경 = warning | — | 고침 | 글리프(✕ !) → SVG. 시각은 캔버스처럼 잠긴 시각 = `locked_until_us` − 10분(PRD `account_locked` "5회 실패 10분"). 전엔 풀리는 시각 "HH:MM 까지". "로그인 중 · 관제석" · 마지막 로그인은 남김(5절) |
| S12-01 | 고른 사용자 · 잠금 해제 · 비밀번호 초기화 · 편집 | 있음 | 같음 | tb 바탕 | 이름 600 + ID mono | tb · ln | 상태 아이콘 + 글 | (머리 ?) | 고침 | [편집](고스트) 더함, 버튼은 좁으면 다음 줄(캔버스 flex-wrap) |
| S12-02 | 권한 프로파일 | 있음 | 같음 | 행 25 | 이름 12(고른 것 600) · 메타 tx3 11 오른쪽 | sel + 왼쪽 3px ac · 행 선 없음 | — | "S12-02 권한 프로파일" | 고침 | 메타를 캔버스처럼: 기본 · 기본 · 영상 없음 · 기본 · audit.view · 사용자 정의 · n명. 바꾼 동안 목록을 흐리게 하지 않고 고르기를 막고 알림 |
| S12-03 | 전역 권한 | 있음 | 같음 | 흘림(gap 14) | mono 12 tx2 | — | — | "S12-03 전역 권한" | 고침 | 3열 격자 → 줄바꿈 배치(FlowLayout). 항목은 서버 kGlobalAll − audit.view(캔버스 7개보다 많다 — 서버 목록이 기준) |
| S12-04 | 제목 · 범례 | 있음 | 범례가 제목 줄 오른쪽 | 범례 칸 18×16 | 11 tx3 | ac · rec · ln3 점선 · ln2 | 칸을 선으로 그림(글리프 아님) | "S12-04 카메라 권한 맵" | 고침 | 전엔 범례가 따로 한 줄 · 32×24 칸 |
| S12-04 | 권한 맵 표 | 있음 | 같음 | 칸 32×24 · 행 31 · 범위 열 ≥200 | 머리 tx3 500 · 지역 500 · 그룹 tx2 기울임 | 머리 tb · 행 아래 ln · 상자 pn + ln + 8 | 허용 ✓ 채움 ac · 거부 ✕ 채움 rec · 상속 점선 · 없음 · · 저장 전 = evt 2px 점선 바깥 | (S12-04 ?) | 고침 | 칸을 PermCell 로 직접 그림. 머리 바탕 · 행 선 더함. 표 높이까지만 차지(빈 상자 없음). Tab · Space 그대로 |
| S12-05 | 정책 | 있음 | 같음 | 흘림(gap 10 16) · PTZ 56 · 동시 44 · IP 130 | 이름 12 tx2 · 값 mono | 입력 테두리는 앱 QSS | 서버 준비 중 = warning + 글 | "S12-05 정책" | 고침 | 2쌍 격자 → 흘림(DOM 순서 · 넘칠 때만 줄바꿈 — `PolicyFlowsLikeCanvasFlexWrap`). 동시 로그인 칸은 캔버스 폭 44 로 고정(0 = "제한 없음" 일 때만 넓힘 — 전엔 늘 "제한 없음" 폭이라 한 칸씩 밀렸다). 줄 수 차이는 5절. 잠금 방식 · 유휴 · 근무 시간은 서버가 lock_mode 를 돌려줄 때만 켜짐 |
| S12-06 | 실효 권한 미리보기 | 있음 | 같음 | 300 폭 · 열 72/58/나머지 | 12 · 결과 600 · 근거 tx3 12 | pn · ln | 허용 check-circle(okt) · 거부 x-circle(rect) · 없음 circle(tx4) | "S12-06 실효 권한 미리보기" | 고침 | 사용자 상자 글 "이름 (ID) · 프로파일 + …". 카메라 = 구획(.seg, 4대 이하) · 많으면 목록 상자. 처음 카메라 = 캔버스 pvCam 4(BulletCam1): 고친 프로파일에 자기 규칙(예외)이 있는 첫 카메라, 없으면 첫 카메라 — 사람이 고른 뒤로는 그대로(전엔 늘 첫 카메라 PTZ-01 이라 캔버스의 거부 미리보기가 안 보였다). 근거 글은 캔버스처럼 "101호 · BulletCam1 · 거부 우선 · 변경됨" — 프로파일 이름은 고치는 프로파일이 아닌 다른 프로파일이 정했을 때만 붙인다 |
| S12-06 | 저장하면 | 있음 | 같음 | — | 600 · 12 · 끊김 요약 600 | 축소면 rect · 아니면 tx3 | 글 | — | 고침 | "변경 없음" / "권한이 줄어듭니다 · 열린 영상은 서버가 즉시 끊습니다" / "끊기는 영상 세션 없음". "로그인 중 n" · 세션 수는 남김 |
| S12-07 | 저장 확인 창 | 있음 | 같음 | 520 | 제목 600 · 변경 n건 tx3 · 어디 / 이전(tx3) → 이후(ac · rect · tx3 600) | 머리 · 바닥 ln 선 · 끊김 행 bb + bl | 끊길 세션 목록 = warning "서버 준비 중" + ? | "S12-07 저장 확인" | 고침 | 전엔 축소면 바로 DangerConfirm(캔버스 창을 건너뜀) · 글 한 덩이. 이제 늘 S12-07 → 축소면 [적용] 뒤 위험 확인(2단계, 그림 `Roles-danger-after.png`) · ✕ 닫기. 머리글 · 바닥 글 차이는 5절 |
| S12-01 대화 | 잠금 해제 · 비밀번호 초기화 확인 | 있음 | 같음 | 460 | 이름 열 72 tx3 | 머리 · 바닥 선 | — | — | 고침 | ✕ 닫기 · 캔버스 칸 그대로: 잠금 해제 = 잠긴 이유 "비밀번호 n회 실패" · 시각 · 위치 "MM-DD HH:MM"(잠긴 시각 — 전엔 "풀리는 시각") + 위치(IP) 서버 준비 중 ? · 기록. 초기화 = 결과 · 다음 로그인 · 열린 세션 "있으면 모두 즉시 끊김" + 세션 수 서버 준비 중 ?. 사유 칸은 남김(5절) |
| S12-01 대화 | 임시 비밀번호 | 있음 | 같음 | 420 | mono 17 · bg + ln3 | — | warning + "창을 닫으면 …"(evt) | — | 고침 | ! 글리프 → SVG |

## 3. DCLogic 핸들러 대조표

| 캔버스 핸들러 | 상태 전환(캔버스) | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|
| `setTheme` | 테마 | AppBar(공용) · 화면은 토큰 QSS 로 다시 칠함 | 예 | `ThemeSwitchRepaintsWithTokens`(다크 → 라이트 → 다크마다 바탕 = pn · 허용 칸 = ac 화소) · grab 라이트 |
| `u.pick` | user = 그 사용자 | 목록 누름 → `selectUser` · 고른 사용자 칸 · 미리보기 사용자 | 예 | `RolesCanvasTest.UnlockNeedsAckThenShowsJustUnlocked` |
| `c.cycle` | 없음 → 허용 → 거부 → 없음, notice 지움 | `cycle()` · 칸 클릭 · Space, 알림 숨김, 점선 · "저장 안 됨 · n건" | 예 | `CycleGoesNoneAllowDenyAndClearsNotice` |
| `pc.pick` | pvCam(처음 4 = BulletCam1) | 카메라 구획 → `pickPreviewCamera`. 처음 = 자기 규칙이 있는 카메라(BulletCam1) | 예 | `PreviewCameraSegmentPicks`(처음 BulletCam1 · 거부 근거 → PTZ-01 누름 → 프로파일을 오가도 유지) |
| `revert` | cells = base, notice 지움 | [되돌리기] · Ctrl+Z → `revert()` | 예 | `RevertRestoresBaseAndClearsNotice` |
| `openSave` | dlg = save | [저장] · Ctrl+S → S12-07(깨끗하면 Ctrl+S 는 아무것도 열지 않음) | 예 | `SaveButtonAndCtrlSOpenConfirm`([저장] 클릭 · Ctrl+S 키) · `ReductionSaveGoesThroughDangerStep` |
| `applySave` | base = cells, notice "적용됨 · 끊긴 세션 없음 / 영상 세션 n개 끊김 · 감사 기록" | [적용] → (축소면 위험 확인) → PUT /roles/{id} → 알림 "적용됨 · 끊긴 세션 없음 / 회수된 영상 세션은 서버가 끊음 · 감사 기록" | 예(세션 수는 남김) | `ReductionSaveGoesThroughDangerStep` · `CycleGoes…` |
| `closeDlg` | dlg = '' | ✕ · [취소] · Esc | 예 | `CloseAndCancelKeepDraft` |
| `openUnlock` · `openReset` | dlg = unlock/reset, ack = false | [잠금 해제](잠긴 계정만) · [비밀번호 초기화] 버튼 | 예 | `UnlockNeeds…` · `ResetShows…`(둘 다 버튼을 눌러 연다) |
| `toggleAck` | ack 반전 → [잠금 해제]/[초기화] 켜짐 | 본인 확인 체크 — 켜지려면 사유도 있어야 한다(다름, 5절) | 예(조건 더함) | `UnlockNeeds…`(체크만으로는 꺼짐 → 사유를 넣으면 켜짐) |
| `applyAcct`(unlock) | locked 해제 · "잠금 해제됨 · 방금" · notice "{id} 잠금 해제 · 감사 기록" | POST /users/{id}/unlock {reason} → 같은 상태 글 · 알림 | 예 | `UnlockNeedsAckThenShowsJustUnlocked` |
| `applyAcct`(reset) | dlg = temp · notice "{id} 비밀번호 초기화 · 감사 기록" | POST /users/{id}/password-reset {password, reason} → 임시 비밀번호 창 · 알림 | 예(전엔 PUT /users/{id} — 계약대로 고침) | `ResetShowsTemporaryPasswordOnce` |
| (핸들러 없음) [추가] · [편집] · [복사] | — | 추가: POST /users(임시 비밀번호 · 만든 계정 고름) · 편집: PUT /users/{id}(이름 · 프로파일 · 활성) · 복사: 클립보드 | 예 | `AddUserKeepsAuditorAloneAndShowsPassword` · `EditUserShowsServerRefusal` |

## 4. 화면 상태 · 권한 · 위험 동작

| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 |
|---|---|---|---|---|
| 불러오는 중 | ScreenState(S12-state · S12-01-state) | 캔버스에 상태 보기 없음 | 같음 | |
| 빈 상태 | 프로파일 0 → "권한 프로파일이 없습니다" + [다시 불러오기] · 사용자 0 → "[추가] 로 계정을 만듭니다" | — | 고침 | 다음 행동 버튼 더함 |
| 오류 | 응답 없음 · 5xx → 다시 시도 | — | 같음 | |
| 권한 없음 | GET /roles 403 → 권한 없음 카드 · role.manage 없음 → 읽기 전용(저장 숨김, 칸 비활성 + 툴팁 "권한: role.manage 필요") · user.manage 없음 → [추가] · [초기화] · [편집] 비활성 + 툴팁 | — | 고침 | 사용자 버튼 툴팁 더함 (`NoUserManageDisablesAccountButtonsWithTooltip`) |
| 서버 전환 중 | SessionManager Reconnecting → 칩 arrows-clockwise "서버 전환 중 · 변경 잠김", 칸 · 저장 · 계정 버튼 잠김. 전환 때문에 실패한 저장은 Online 이 되면 같은 사유로 다시 보냄 | — | 고침(새) | `SwitchingLocksEditsAndResendsAfter` |
| 저장 실패 | 띠 "저장 실패 · 이유 · 변경 n건 유지" + [다시 저장] [버리기] | — | 같음 | 글리프 → SVG |
| 위험 동작 | 권한 축소 저장 = S12-07 → DangerConfirm(사유 + 프로파일 이름). 잠금 해제 · 초기화 = 본인 확인 + 사유 | 캔버스는 1단계 | 고침 | 공통 규칙 "권한 축소 · 잠금 해제" |
| 기본 · 감사자 프로파일 | 기본 = 칸 · 전역 · 정책 비활성 + 툴팁(서버 409 builtin). 감사자 = 안내 줄 + 비활성 | — | 고침 | 전엔 기본 프로파일도 고칠 수 있게 보였고 저장이 409 로 실패 |
| 직무 분리 | [추가] · [편집] 에서 감사자를 고르면 다른 프로파일 비활성(반대도) + 툴팁 | — | 고침(새) | E2E-S12-02 |

## 5. 남긴 차이와 이유

| 요소 ID | 차이 | 이유 |
|---|---|---|
| S12-01 | 상태에 "● 로그인 중 · 관제석 n" · 마지막 로그인 "10-23 08:58 · NODE-A" 가 없고 "활성" | 서버 기능 — `GET /users` 에 로그인 상태 · 마지막 로그인 필드가 없다(PRD 계약에도 없음) |
| S12-01 | 잠금 해제는 "서버 준비 중" 표시(실서버) | 서버 기능 — `GET /users` 에 `locked_until_us` · `failed_count` 가 없다(엔드포인트 `POST …/unlock` 은 있음) |
| S12-01 | "비밀번호 만료 7일 전" | 서버 기능 — 사용자 JSON 에 비밀번호 변경 시각이 없다(로그인 응답 `password_expired` 만) |
| S12 머리 · S12-06 · S12-07 | "로그인 중 n" · "열린 영상 n개" · 끊길 세션 목록(누가 · 무엇) | 서버 기능 — 열린 영상 세션 조회 REST 계약이 PRD 에 없다. 축소 여부로 "서버가 즉시 끊습니다" 를 알리고 목록 자리는 "서버 준비 중" + ? |
| S12 가운데 | 메타 "변경 2026-10-20 admin" 없음 | 서버 기능 — 프로파일 JSON 에 변경 시각 · 변경자가 없다 |
| S12-05 | 잠금 방식 · 유휴 잠금 · 근무 시간 칸이 없다 — 대신 전체 보안 정책 한 줄(읽기 전용) | PRD R8.6 결정(2026-11-27 spare 12): 잠금 방식 · 유휴 잠금은 프로파일이 아니라 전체 정책(`GET/PUT /system/security-policy`), 근무 시간 · 관제석 덮어쓰기는 PRD 에 없다. 디자인 문서와 PRD 의 차이는 사용자 보고 |
| S12-06 | 미리보기 사용자는 목록에서 고른 사용자를 따른다(캔버스는 따로) | 의도 — 고른 계정의 실효 권한을 바로 보게 |
| S12-07 | 축소면 2단계(위험 확인) | 공통 규칙 "위험 동작"(권한 축소 = 사유 + 2차 확인)이 캔버스보다 우선 |
| 화면 전체 | 왼쪽에 설정 목록 220 · 아래 상태 표시줄 · AppBar 제목 "Open NVR"(캔버스 "NVR Client") · crumb "설정 › 사용자 · 권한" 없음 | 공용 부품 — MainWindow 설정 작업 공간 · AppBar crumb |
| S12-05 | 입력 칸 테두리(ln3) 가 캔버스보다 흐림 · 숫자 칸은 화살표 없음 | 공용 부품 — 앱 QSS 의 QSpinBox · QComboBox 모양 |
| S12-03 | 항목이 캔버스(7)보다 많다(user.manage · role.manage · region · group · cluster · request.manage) | 서버 계약 — kGlobalAll − audit.view 가 기준 |
| S12-01 대화 | 잠금 해제 · 초기화 확인 창에 사유 칸(필수)이 더 있다. [잠금 해제] · [초기화] 는 본인 확인 체크(캔버스 toggleAck)만으로는 켜지지 않고 사유까지 있어야 켜진다 | 설계 문서 S12-01 "확인 창(본인 확인 체크 · 사유)" · PRD `POST /users/{id}/unlock` · `…/password-reset`(사유) · 공통 규칙 "위험 동작"이 캔버스보다 우선 |
| S12-01 대화 | 잠금 해제 "시각 · 위치" 에 위치(IP)가 없고 "위치 서버 준비 중" + ? (캔버스 "10-23 14:02 · 10.0.1.24") | 서버 기능 — 사용자 JSON 에 잠긴 곳(마지막 실패 로그인 IP)이 없다. 시각은 계약대로 `locked_until_us` − 10분 |
| S12-01 대화 | 초기화 "열린 세션" 이 수("n개 즉시 끊김" · "없음") 대신 "있으면 모두 즉시 끊김" + "세션 수 서버 준비 중" ? | 서버 기능 — 사용자별 열린 세션 수를 주는 REST 계약이 PRD 에 없다(서버는 초기화 때 세션을 모두 끊는다) |
| S12-05 | 정책 칸이 캔버스 그림(5 · 2 두 줄)과 달리 세 줄 [재생 범위 · PTZ · 동시 로그인] / [허용 IP · 근무 시간 · 잠금 방식] / [유휴 잠금] | 공용 부품 두 가지 — ① 설정 목록 220 때문에 가운데 칸이 660(캔버스 880) ② 본문 글꼴이 맑은 고딕(theme.cpp 결정)이라 한글 이름 · 고르기 칸이 캔버스 그림(헤드리스 Chrome 의 IBM Plex Sans KR)보다 넓다. 재 보면 첫 넷 = 165 + 134 + 114 + 174 + 간격 48 = 635 > 칸 624(캔버스 글꼴이면 606). 같은 글꼴이면 캔버스 flex-wrap 도 같은 자리에서 넘긴다 — 놓는 규칙(DOM 순서 · gap 10 16 · 칸 폭 56 · 44 · 130)은 같고 시험으로 고정(`PolicyFlowsLikeCanvasFlexWrap`). 간격을 16 보다 줄여 맞추는 것은 하지 않았다(토큰 위반 · 1px 차이로 흔들림) |
| S12-07 | 빨간 머리글이 "열린 영상 1개를 서버가 즉시 끊습니다" 대신 "권한이 줄어듭니다 · 열린 영상은 서버가 즉시 끊습니다", 바닥 글에 "로그인 중 2" 없음("영향 사용자 3 · 감사 로그에 기록") | 서버 기능 — 열린 영상 세션 · 로그인 중 세션 수 REST 계약이 없다. 축소 여부로 "서버가 즉시 끊는다" 를 알린다 |
| S12-07 | 권한 축소면 [적용] 뒤 공용 위험 확인 창(`S12-07-danger` — 사유 + 프로파일 이름 입력 · [적용] [취소])이 한 번 더 뜬다. 그림 `Roles-danger-after.png` | 공통 규칙 "위험 동작"(권한 축소 = 사유 + 2차 확인). 창 모양은 공용 DangerConfirm |
| S12-04 | 실서버 데모에는 사용자 정의 프로파일이 없어 헤디드 E2E 에서 칸을 바꾸는 흐름(E2E-S12-03 · 05)을 못 돈다 | 데모 데이터 — 캔버스에 "프로파일 만들기 · 복제" UI 가 없다. 단위 시험(offscreen)으로 덮음 |

## 6. 전후 이미지

- `img/roles/Roles-base-before.png` · `Roles-base-after.png`(왼쪽 캔버스 · 오른쪽 클라이언트, 다크) · `Roles-light-after.png`
- `img/roles/Roles-save-canvas.png` · `Roles-save-before.png` · `Roles-save-after.png`(저장 확인)
- `img/roles/Roles-unlock-canvas.png` · `Roles-unlock-before.png` · `Roles-unlock-after.png`(잠금 해제)
- `img/roles/Roles-temp-canvas.png` · `Roles-temp-before.png` · `Roles-temp-after.png`(임시 비밀번호)
- `img/roles/Roles-reset-canvas.png` · `Roles-reset-after.png`(비밀번호 초기화 확인) · `Roles-danger-after.png`(권한 축소 위험 확인 — 캔버스에 없음)
- 검토 뒤 다시 찍음(2026-10-26): base · light(미리보기 BulletCam1 거부 · "잠김 · 5회 실패 HH:MM") · unlock(시각 · 위치) · save · temp

## 7. 다룬 SB 흐름 · 시나리오(헤디드 — 돌리지 않음)

- S12 화면 · E2E-S12-02 — `apps/nvr-client/e2e/scenarios/s12-roles.json`(서버 상태를 바꾸지 않는다 · 캔버스 S12 비교)
- SB15 · E2E-S12-01 — `apps/nvr-client/e2e/scenarios/s12-sb15-account.json`(계정 추가 → 비밀번호 초기화 → 비활성. `-Reset` 데모에서 한 번)
- 두 시나리오 모두 고정 대기(pause)를 없앴다: settings.open 은 `expect {known:true}`, grab 앞 대기는 뺐고(grab 은 동기 그리기),
  "깨끗하면 Ctrl+S 는 아무것도 열지 않는다" 는 Ctrl+S → [추가] 클릭 → 창이 뜰 때까지 대기(앞 키가 처리됐다는 증거) → `S12-07` 없음 확인.
  값 없이 있기만 보던 단계(S12-01-count · S12-06-mark-0)에 expect 를 붙였다
- 단위 시험(offscreen): `ctest -R Roles` — RolesLogic 8 · RolesPageTest 14 · RolesCanvasTest 16 · RolesInstall 1 · RolesGrab 1(건너뜀) = 40.
  버튼 배선([저장] · Ctrl+S · [잠금 해제] · [비밀번호 초기화])은 누르거나 키를 넣어 연다(전엔 askSave() 등을 직접 불렀다)
