# S1 라이브 작업 공간 — 대조 기록

## 1. 기준
- 보드: `Main.dc.html`(canvas.json 제목 "S1 라이브 관제(메인)") · 캔버스 1440×900 · 배율 1(클라이언트 PNG 96 dpi)
- 문서: [설계 문서](../2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md) "화면별 요소 — S1 라이브 관제" · 공통 규칙 · T0–T13 ·
  [디자인 시스템](../2026-10-24-nvr-디자인-시스템.md) 3절(의미 색 · 모양 짝) · 4절(글자) · 5절(간격) · 11절(버튼 · 토스트 · 대화 상자 · `?`)
- canvas.json 메모 `n_s1`: S1-01 ~ S1-19 + "? = 각 영역 설명 팝업"
- 클라이언트: 브랜치 `cs/s1-live`(기준 `client-batch`), 화면 폴더 `apps/nvr-client/src/screens/live`
- grab: `apps/nvr-client/tests/screens_live/live_grab_test.cpp`(`LiveGrab.States`) — 캔버스와 같은 가짜 데이터(탭 4개 · 카메라 11대 ·
  이벤트 6건 · NODE-A/B · 복제 지연 0.4초 · 연결 46/48 · 저장 F: 88% · 지역 순서(sort) · 그룹 3개 · recording_state)로 주 창 전체를
  offscreen 1440×900 에 띄워 상태마다 PNG. **늘 돈다**(평소 검사에서도 상태마다 화면 구조를 단언) — 그림은 `NVR_GRAB_DIR`(없으면 임시 폴더).
  기다림은 모두 조건 대기(이벤트 · 트리 · 상태 표시줄 · 타일 영상 · 이벤트 테두리 켜짐 · PTZ 응답 · 저장 글). 고정 sleep 없음.
  레이아웃 동기화는 시험용 원격(`memory_layout_remote.h`)을 붙여 "자동 저장됨 · 저장 대기 n건" 을 실제 LayoutSync 로 낸다.

```powershell
$env:NVR_GRAB_DIR = "<폴더>"; $env:QT_QPA_FONTDIR = "C:\Windows\Fonts"   # + Qt · FFmpeg bin 을 PATH 에
ctest --test-dir build/check -C Release -R LiveGrab --output-on-failure
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board S1 -Client <폴더>/live-base.png -Out docs/designs/fidelity/img/live/Main-base-after.png
#   상태: -State "서버 전환 중" · "전환됨" · "조작 잠금" · "빈 탭" · "알람 조치 메모" · '{"toast":true}'
#   JSON 안에 문자열이 있으면 따옴표를 \" 로 — powershell -File 이 따옴표를 벗긴다:
#   -State '{\"theme\":\"light\"}' · '{\"lock\":true,\"unlock\":true}'
#   (전 판의 Main-light-before/after 는 이 때문에 캔버스 반쪽이 다크로 그려졌다 — 아래 6절)
```

## 2. 요소 대조표

| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S1-01 | 상단 바(AppBar) | 있음 | 같음 | 40+32 | 앱 이름 다름 | ch · tb | — | — | 남김 | 공용 부품 — 제목 "Open NVR — 사용자"(조립 AppController) · 관제센터 이름(crumb) · 사용자 메뉴 "admin ▾"(setUser) 를 조립이 넣지 않음 · 리소스 배지는 이 PC 표본기(offscreen grab 에는 없음 "CPU —"). 5절 공용 요청 |
| S1-02 | 작업 공간 전환 | 있음 | 같음 | 같음 | 같음 | acb · act | — | — | 같음 | AppBar 안 |
| S1-03 | 분할 프리셋 5개 | 있음 | 같음 | 28 · 썸네일 22×14 | 접근 이름 1분할 … 1+7 | pn · ln2 / 켜짐 acb · ac | 켜진 것 = 바탕 | 도구줄 `?`(분할 · 탭 순환) | 같음 | |
| S1-04 | 편집 | 있음 | 같음 | 28 | 편집 | 고스트 | — | — | 같음 | grid.edit {tab} |
| S1-05 | 순환 토글 | 있음 | 같음 | 28 | 순환 ↔ 순환 중 | 보조 / 켜짐 acb · ac · act | ⟳ 아이콘 + 글 | 같음 | 같음 | |
| S1-06 | 모니터로 분리 | 있음 | 같음 | 28 | 툴팁 | tx2 | — | — | 같음 | |
| S1-07 | 검색 · 명령 | 있음 | 오른쪽 끝 | 220 · 28 | 검색 · 명령 / Ctrl+K | tx4 | 돋보기 | — | 같음 | |
| S1-08 | 카메라 트리 | 있음 | 왼쪽 | 도크 | 거의 같음 | — | ● ○ | 있음 | 고침(일부 남김) | 지역 순서(본관동 → 정문 · 1층 로비 · 2층 복도 → 별관동 · 주차장 · 외곽) · ○ 녹화 안 됨(복도 DomeCam4) · PTZ 꼬리표 · 잠금 때 흐림(0.45) + 조작 막음. 남김: 도크 제목 "카메라" 두 번(공용 MainWindow) · 필터 칩 글 · 후문 꼬리표 '알람'(트리 규칙: 알람 > 끊김) · 고른 줄 바탕 — camera_tree 카드 |
| S1-09 | 그리드 탭 바 | 있음 | 같음 | 탭 30 | 탭 · + · 오른쪽 저장 글 | tb · ln · 활성 bg/ln2/tx | — | — | 고침 | 오른쪽 "자동 저장됨 HH:MM"(서버 판과 같을 때부터) · 전환 중 "저장 대기 1건 · 전환 뒤 전송"(올리지 못한 판 수, 없으면 "저장 보류 · 전환 뒤 전송") · 탭이 늘어도 저장 글이 잘리지 않게 |
| S1-10 | 카메라 타일 | 있음 | 같음 | 그리드 | 이름 · OSD · 스트림 칩 | 영상 고정색 v* | ● REC | — | 남김 | 공용 부품 tile_widget — OSD 날짜+시각(캔버스 시각만) · 좁은 칸 REC 글 생략 · "○ 녹화 안 됨" 글 생략 · 스트림 칩 "SUB 640×360 · 15fps"(캔버스 SUB · 큰 칸 "MAIN · 자동") |
| S1-11 | 이벤트 타일 | 있음 | 같음 | — | ⚑ | vev 2px | ⚑ 아이콘 | — | 고침(일부 남김) | 평상 grab 에서 주황 2px 테두리가 보인다(깜박임 켜진 쪽을 조건 대기). 좁은 칸의 "⚑ 모션" 글 생략은 tile_widget(공용) |
| S1-12 | 끊김 타일 | 있음 | 같음 | — | 연결 끊김 · network · 3회차 | vrec | ✕ | — | 남김 | 공용 부품 tile_widget — 둘째 줄 "재연결 3회차 · 8초 후" · 이름 흐림 · 전환 중 T4 유지 |
| S1-13 | 빈 칸 · 빈 탭 · 드롭 | 있음 | 같음 | 카드 | 빈 탭 · 안내 · [분할 편집] [탭 닫기] | pn · ln3 · tx4 | — | — | 고침 | 카드 맨 위 그리드 + 더하기 아이콘 28px(tx4, "S1-13-icon") — 라이브 화면이 grid_view 카드에 얹는다 |
| S1-14 | 실시간 이벤트 패널 | 있음 | 오른쪽 도크 | 260–330 | 실시간 이벤트 · 미확인 n · 행 | pn · 막대 · 글 | ◆ ▲ ● ✓ | 있음 | 고침 | 머리의 닫기 ✕ 제거(접기는 Ctrl+E) · 정보 = ● record-fill(ac) |
| S1-15 | PTZ | 있음 | 이벤트 아래 | 30 패드 | PTZ · 카메라 · 제어 중 | pn · ln2 | — | 있음 | 고침 | "제어 중: 누구"(GET …/ptz controller.user, 없으면 없음) · locked → "· 잠김" + 조작 막음 · 패드 30×30 보조 버튼 테두리(ln2 · r-md) |
| S1-16 | 상태 표시줄 | 있음 | 아래 | 24 | 노드 · 상대 노드 · 지연 · 연결 · 녹화 · 저장 · 디코더 · 암호 | ch · tx3 · 값 tx | ● ✕ ⟳ ▲ ◆ | 주 창 끝 `?` | 고침 | 연결 n/N = health.connected / cameras(캔버스 46/48, 없으면 이 화면 타일) · "NODE-B Standby · 지연 0.4초"(health.replication.lag_ms) · 탭 전환 · 닫기 · 영상 상태가 바뀌면 바로 다시 센다(전: 1초 주기라 0/0 이 남았다) |
| S1-17 | 서버 전환 배너 | 있음 | AppBar 아래 | 30 | 전환 중 … · 전환됨 · 공백 구간 보기 | wb/wl/evt → okb/okt | ⟳ · ✓ | 있음 | 같음 | |
| S1-18 | 조작 잠금 | 있음 | AppBar 아래(도구줄을 밀어 냄) | 32 | 조작 잠김 · 관제석 · 시각 · [잠금 해제] → 비밀번호 · [취소] · [해제] | acb · ac · act | 자물쇠(lock-simple) | 있음 | 고침 | ControlLockBand: login 띠를 캔버스 단계로(닫힘/열림) · [다른 사용자로 로그인] 숨김 · 띠 높이만큼 빈 도구줄 줄 "S1-18-space" 로 도구줄을 아래로 · 도구줄 · 탭 · 트리 · PTZ 불투명도 0.45. 해제 = LockManager 의 POST /api/v1/auth/unlock |
| S1-19 | 알람 조치 메모 창 | 있음 | 가운데 | 424 | (전 판 그대로) | pn · ln3 · r-xl | ◆ | 있음 | 고침 | 주 창 위 어두운 막(sh, "S1-19-scrim") — 캔버스 memo 바탕 |
| (아래) | 아래 타임라인 | 머리 줄만 | 아래 | 24 | ▸ 타임라인 | tb · ln · tx3 | — | — | 고침 | 캔버스 S1 에 없는 패널 — 처음에는 머리 줄 한 줄, 누르면 레인(S1-timeline-toggle). 그리드가 캔버스 높이를 갖는다 |
| 토스트 | 되돌리기 | 있음 | 그리드 아래 가운데 | 360 | '새 탭' 닫힘 · 되돌리기 | pn · ln3 | — | — | 고침 | host = 라이브 화면(LivePage), 가운데 정렬. 폭 360(kit Toast 고정)은 캔버스보다 넓다 |

## 3. 화면 상태 대조표

| 상태(캔버스 '상태 보기') | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 평상 | grab 처음 | 같음(타일 · AppBar 공용 차이만) | 고침 | Main-base-before.png → Main-base-after.png |
| 서버 전환 중 | `banner()->startSwitching("NODE-B")` + 오프라인에서 레이아웃 변경 | 같음 | 고침 | "저장 대기 1건 · 전환 뒤 전송" — Main-switching-after.png |
| 전환됨 | `banner()->finish("NODE-B")` | 같음 | 고침 | 타일 ● REC 로 돌아옴(새 노드 GET /cameras recording_state) · "자동 저장됨" — Main-done-after.png |
| 조작 잠금 | 의도 `session.controlLock {on:true}`(login 모듈) | 같음 | 고침 | 띠 · 자물쇠 · [잠금 해제] · 도구줄 아래로 · 흐림 — Main-lock-after.png |
| 조작 잠금 · 해제 칸 | [잠금 해제](openUnlock) | 같음 | 고침 | 비밀번호 · [취소] · [해제] — Main-lock-open-after.png(캔버스 `{"lock":true,"unlock":true}`) |
| 빈 탭 | [+] | 같음 | 고침 | 아이콘 — Main-empty-after.png |
| 알람 조치 메모 | 알람 행 [확인] | 같음 | 고침 | 어두운 막 — Main-memo-after.png |
| 되돌리기 토스트 | 빈 탭 [탭 닫기] | 같음 | 고침 | 첫 탭(정문 감시 · 4x4m) 활성 · 토스트 그리드 아래 가운데 — Main-toast-after.png |
| 라이트 테마 | `ThemeManager::setTheme(Light)` | 같음 | 고침(대조 다시) | 캔버스도 라이트로 그렸다 — Main-light-after.png |
| 불러오는 중 · 오류 · 권한 없음 · 서버 준비 중 | 이벤트 · PTZ · 타임라인의 `ScreenState` | 해당 | 같음 | 403 → "권한: EVENT 필요" · 404 → 서버 준비 중 |
| 저장 실패 | 메모 창: 서버가 거절하면 메모 유지 + 원인 + 다시 시도 | 해당 | 같음 | MemoFallsBackToEventAckAndHandoverNeedsServer |

## 4. 핸들러 대조(Main.dc.html DCLogic)

| # | 캔버스 핸들러 | 바뀌는 상태 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|
| 1 | `setTheme`(AppBar on-theme) | theme | AppBar 테마 단추(공용) → ThemeManager → 라이브 화면 위젯이 새 토큰으로 다시 칠함 | 됨(라이브 쪽) | ThemeSwitchRepaintsLiveScreen · LiveGrab live-light |
| 2 | `p.pick`(분할 프리셋 5) | preset | S1-03 → applyGridPreset | 됨 | PresetPickChangesActiveTabShape |
| 3 | `toggleRotation` | rotating · 글 | S1-05 → "순환 중" · "다음 탭까지 n초" | 됨 | ToggleRotationShowsCountdown |
| 4 | `m.pick`(트리 지역/그룹/전체) | tree | 트리 세그먼트(camera_tree 모듈, 라이브 왼쪽 도크) | 됨(camera_tree) · 라이브 조립에서 시험 | TreeModePickSwitchesSegment |
| 5 | `t.pick`(탭) | tab | QTabBar → setActiveTab · 그리드 · 닫기 x · 상태 표시줄 다시 셈 | 됨 | TabPickSwitchesGridAndCloseButton · StatusConnectionCountFollowsActiveTab |
| 6 | `addTab` | extraTab · tab=t5 · toast=false | [+] → "새 탭"(같은 분할) 활성 · 빈 탭 안내 + 아이콘 | 됨 | AddTabCloseUndoAndHideToast |
| 7 | `closeTab` | extraTab=false · **tab=t1** · toast=true | 바로 저장 + 첫 탭 활성 + 토스트(그리드 아래 가운데) | 됨 | 같음(활성 탭 · 토스트 자리 단언) |
| 8 | `undoClose` | extraTab · tab=t5 · toast=false | 토스트 [되돌리기] · Ctrl+Z → 닫은 탭 다시 활성 | 됨 | 같음 · ClosingTabPostsUndoToastThatRestoresIt |
| 9 | `hideToast` | toast=false | 토스트 ✕ — 되돌리지 않음 | 됨 | 같음 |
| 10 | `foClear` | fo=off | 배너 ✕ | 됨 | FailoverSwitchingDoneAndClear(전환됨 뒤 타일 REC 단언) |
| 11 | `openUnlock` | unlock=true | [잠금 해제] → 비밀번호 · [취소] · [해제] | 됨(ControlLockBand) | ControlLockDimsControlsAndRestores |
| 12 | `closeUnlock` | unlock=false | [취소] → 닫힘 단계, 보내지 않음 | 됨 | 같음 |
| 13 | `doUnlock` | lock=false · unlock=false | [해제] → POST /api/v1/auth/unlock {password}(틀리면 오류 · 잠금 유지) → 덮개 사라짐 → 흐림 · 빈 줄 되돌림 | 됨(해제는 LockManager, 시험은 실제 길) | 같음(세션 로그인 + 가짜 서버 401/200) |
| 14 | `e.ack`(정보) | acked[i] | [확인] → POST /events/{id}/ack → "확인됨" | 됨 | InfoAckShowsConfirmedNote |
| 15 | `e.ack`(알람) | memo=i · memoResult=done | [확인] → S1-19 메모 창 + 어두운 막 | 됨 | AlarmAckOpensMemoAndCancelKeepsIt |
| 16 | `r.pick`(결과) | memoResult | 조치 완료 · 오경보 · 인계 | 됨 | 같음 · MemoFallsBack… |
| 17 | `memoCancel` | memo=null | 닫기 — POST 0건(어느 경로든), 막 걷힘, [확인] 유지 | 됨 | AlarmAckOpensMemoAndCancelKeepsIt |
| 18 | `memoDone` | acked[memo] · memo=null | 메모 필수 → resolve · 인계 · 이벤트 확인 대체 | 됨 | MemoDoneRequiresMemoThenResolves · MemoFallsBack… · MemoBlockedWhileSwitching |
| — | `dm.pick`(상태 보기) | 검토용 | 제품에 없음 | 해당 없음 | LiveGrab 이 상태마다 grab · 단언 |

정리: 캔버스 핸들러 18개 모두 라이브 화면 시험이 있다. 1(AppBar 단추)과 4(트리 세그먼트)는 다른 부품이 만든 단추이고, 라이브 화면 쪽 반응을 시험한다.

## 5. 남긴 차이와 이유

| 요소 ID | 차이 | 이유 |
|---|---|---|
| S1-01 | 제목 "Open NVR — admin"(캔버스 "NVR Client") · 관제센터 이름 없음(PRD 로그인 응답 · 클라이언트 설정에 출처가 없다 — 서버 계약 카드) · offscreen 리소스 배지 "—". 사용자 메뉴 "admin ▾"(세션 잠금 · 로그아웃)는 2026-11-26 U-019 S1 에서 조립 | 공용 부품 — AppBar · 조립(AppController 가 setCrumb 를 부르지 않음) |
| S1-08 | 도크 제목 "카메라" 두 번 · 필터 칩 글(온라인/오프라인/녹화 중/알람/권한 없음) · 후문 '알람'(캔버스 '끊김') · 고른 줄 바탕 · 개수 10/11 | camera_tree 카드 · 공용 MainWindow 도크 제목 |
| S1-10 · S1-11 · S1-12 | OSD 날짜 · 좁은 칸 REC/⚑ 모션/○ 녹화 안 됨 글 생략 · 스트림 칩 · 끊김 둘째 줄 · 전환 중 끊긴 칸 "정지 화면" | 공용 부품 — tile_widget |
| 토스트 | 폭 360(캔버스는 글 폭) | 공용 kit Toast 고정 폭 |
| 빈 탭 | PTZ 가 "고른 카메라가 없다"(캔버스는 앞 탭의 PTZ-01 그대로) | 빈 탭에는 고를 칸이 없다 — 제품 동작 |

공용 변경 요청(이 카드는 고치지 않음):
- AppController/AppBar: 로그인 뒤 `setCrumb(관제센터 이름)` · `setUser(사용자)` · 제품 이름(캔버스 "NVR Client").
- MainWindow: 화면이 머리를 직접 그리는 도크(cameraTree)의 도크 제목 줄 숨기기(setTitleBarWidget).
- tile_widget: OSD 시각만(HH:mm:ss) · 좁은 칸도 "● REC" · "○ 녹화 안 됨" · "⚑ 유형" 글 · 스트림 칩 "SUB" / 큰 칸 "MAIN · 자동" · 끊김 둘째 줄 "재연결 n회차 · n초 후" + 이름 흐림 · 서버 전환 중 끊긴 칸 T4 유지.
- grid_view: 빈 탭 카드 아이콘을 카드 자체에(지금은 라이브 화면이 얹는다).
- ~~login(LockManager): 띠 아이콘 이름 `lock` → `lock-simple` · 단계(닫힘/열림)를 LockManager 가 직접~~ — 됨(login 카드). 묶음을 합친 뒤
  ControlLockBand 는 자기 단계 · 아이콘을 버리고 LockManager 의 단계(`S1-18-open` ↔ `S1-18-form`)를 따라간다: 아이콘은
  LockManager 의 `S1-18-icon`, [취소] 는 띠의 `S1-18-close-unlock` 하나(LockManager 의 `S1-18-close` 는 숨김).
- kit Toast: 폭을 글에 맞추는 선택.
- 서버: `/system/health` 에 `connected`(영상이 들어오는 카메라 수) · `replication.lag_ms`(설계 S1-16), `GET /cameras/{id}/ptz` 에 `controller{user, priority}` · `locked`(설계 S1-15).

## 6. 전후 이미지
- img/live/Main-base-before.png · Main-base-after.png
- img/live/Main-light-before.png(전 판 — 캔버스 반쪽이 다크로 잘못 그려짐, -State 따옴표) · Main-light-after.png(캔버스도 라이트)
- img/live/Main-switching-after.png · Main-done-after.png · Main-lock-after.png · Main-lock-open-after.png · Main-empty-after.png ·
  Main-memo-after.png · Main-toast-after.png

## 7. 다룬 SB 흐름 · 시나리오(헤디드 — 이 카드에서는 돌리지 않음)
- SB2 화면 구성 — apps/nvr-client/e2e/scenarios/s1-live-sb2-tabs.json
- SB3 알람 처리 — apps/nvr-client/e2e/scenarios/s1-live-sb3-alarm-memo.json
- SB8 유휴 → 조작 잠금 — apps/nvr-client/e2e/scenarios/s1-live-sb8-lock.json([잠금 해제] → [취소] → [잠금 해제] → 비밀번호)
- s1-live-events(✕ 대신 Ctrl+E 로 접기) · s1-live-timeline-flag(머리 줄 펴기 먼저) · s1-live-preset · s1-live-tab-undo
