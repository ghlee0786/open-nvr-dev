# S1 라이브 작업 공간 — 대조 기록

## 1. 기준
- 보드: `Main.dc.html`(canvas.json 제목 "S1 라이브 관제(메인)") · 캔버스 1440×900 · 배율 1(클라이언트 PNG 96 dpi)
- 문서: [설계 문서](../2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md) "화면별 요소 — S1 라이브 관제" · 공통 규칙 · T0–T13 ·
  [디자인 시스템](../2026-10-24-nvr-디자인-시스템.md) 3절(의미 색 · 모양 짝) · 4절(글자) · 5절(간격) · 11절(버튼 · 토스트 · 대화 상자 · `?`)
- canvas.json 메모 `n_s1`: S1-01 ~ S1-19 + "? = 각 영역 설명 팝업"
- 클라이언트: 브랜치 `cs/s1-live`(기준 `client-batch`), 화면 폴더 `apps/nvr-client/src/screens/live`
- grab: `apps/nvr-client/tests/screens_live/live_grab_test.cpp`(`LiveGrab.States`) — 캔버스와 같은 가짜 데이터(탭 4개 · 카메라 11대 ·
  이벤트 6건 · NODE-A/B · 저장 F: 88%)로 주 창 전체를 offscreen 1440×900 에 띄워 상태마다 PNG. 환경 `NVR_GRAB_DIR` 이 있을 때만 돈다
  (offscreen 에서 한글을 그리려면 `QT_QPA_FONTDIR=C:\Windows\Fonts`).

```powershell
$env:NVR_GRAB_DIR = "<폴더>"; $env:QT_QPA_FONTDIR = "C:\Windows\Fonts"   # + Qt · FFmpeg bin 을 PATH 에
ctest --test-dir build/check -C Release -R LiveGrab --output-on-failure
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board S1 -Client <폴더>/live-base.png -Out docs/designs/fidelity/img/live/Main-base-after.png
#   상태: -State "서버 전환 중" · "전환됨" · "조작 잠금" · "빈 탭" · "알람 조치 메모" · '{"toast":true}' · '{"theme":"light"}'
```

## 2. 요소 대조표

| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S1-01 | 상단 바(AppBar) | 있음 | 같음 | 40+32 | 앱 이름 다름 | ch · tb | — | — | 남김 | 공용 부품 — AppBar("Open NVR" · 관제 센터 이름 없음) |
| S1-02 | 작업 공간 전환 | 있음 | 같음 | 같음 | 같음 | acb · act | — | — | 같음 | AppBar 안 |
| S1-03 | 분할 프리셋 5개 | 있음 | 같음 | 28 · 썸네일 22×14 | 접근 이름 1분할 … 1+7 | pn · ln2 / 켜짐 acb · ac | 켜진 것 = 바탕 | 도구줄 `?`(분할 · 탭 순환) | 같음 | 누르면 활성 탭 모양 · 카메라 순서대로 다시 채움, 넘친 카메라는 알림 |
| S1-04 | 편집 | 있음 | 같음 | 28 | 편집 | 고스트 | — | — | 같음 | grid.edit {tab} |
| S1-05 | 순환 토글 | 있음 | 같음 | 28 | 순환 ↔ 순환 중 | 보조 / 켜짐 acb · ac · act | ⟳ 아이콘 + 글 | 같음 | 같음 | 탭 바 오른쪽 "다음 탭까지 n초" |
| S1-06 | 모니터로 분리 | 있음 | 같음 | 28 | 툴팁 "다른 모니터로 분리 (Ctrl+Shift+Right)" | tx2 | — | — | 같음 | window.detach.next |
| S1-07 | 검색 · 명령 | 있음 | 오른쪽 끝 | 220 · 28 | 검색 · 명령 / Ctrl+K | tx4 | 돋보기 아이콘 | — | 같음 | palette.open |
| S1-08 | 카메라 트리 | 있음 | 왼쪽 | 도크 | 다름 | — | — | 있음 | 남김 | camera_tree 화면 카드 — 도크 제목 "카메라" 줄 겹침 · 필터 칩 글 · 줄 높이(공용 MainWindow 도크 제목) |
| S1-09 | 그리드 탭 바 | 있음 | 같음 | 탭 30 | 탭 이름 · + · 오른쪽 상태 글 | 줄 tb + 아래 ln · 활성 bg/ln2/tx · 나머지 tx3 | — | — | 고침 | 닫기 x 는 활성 탭에만(전: 모든 탭에 빨간 기본 닫기 단추) · [+] 이름 "새 탭" · 새 탭은 지금 분할을 따름 |
| S1-10 | 카메라 타일 | 있음 | 같음 | 그리드 | 이름 · OSD · 스트림 칩 | 영상 고정색 v* | ● REC 아이콘 | — | 남김 | 공용 부품 — tile_widget: 좁은 칸은 REC 글 생략 · 스트림 칩 "SUB 640×360 · 15fps"(캔버스 "SUB") |
| S1-11 | 이벤트 타일 | 있음 | 같음 | — | ⚑ 모션 | vev · vevl 2px | ⚑ 아이콘 + 글 | — | 같음 | GridView.flashEvent |
| S1-12 | 끊김 타일 | 있음 | 같음 | — | 연결 끊김 · network · 3회차 | vrec · vbl | ✕ | — | 남김 | 공용 부품 — 캔버스 "재연결 3회차 · 8초 후" 둘째 줄 |
| S1-13 | 빈 칸 · 빈 탭 · 드롭 | 있음 | 같음 | 카드 | 빈 탭 · 안내 · [분할 편집] [탭 닫기] | pn · ln3 | — | — | 남김 | 공용 부품 — 빈 탭 카드의 그리드 아이콘 없음 |
| S1-14 | 실시간 이벤트 패널 | 있음 | 오른쪽 도크 | 260–330 | 실시간 이벤트 · 미확인 n · 행 | pn · 막대 rec/ev/ac/ok · 글 rect/evt/ac/okt | ◆ ▲ ⓘ ✓ 아이콘 + 유형 | 있음 | 고침 | 정보 = info 아이콘(전: REC 점) · 확인 뒤 심각도 표기 유지 + "확인됨"/"조치 기록" · 서버에서 처리된 채 온 알람 "✓ 유형 · 처리됨" · [확인] 작은 버튼(24) · 닫기 x 아이콘 |
| S1-15 | PTZ | 있음 | 이벤트 아래 | 30 패드 | PTZ · 카메라 이름 | pn | — | 있음 | 같음 | 고른 칸이 없으면 빈 상태, 서버 없으면 준비 중 |
| S1-16 | 상태 표시줄 | 있음 | 아래 | 24 | 노드 · 상대 노드 · 연결 · 녹화 · 저장 · 디코더 · 암호 | ch · tx3 · 값 tx(고정폭) | ● ✕ ⟳ ▲ ◆ 아이콘 + 글 | 주 창 끝 `?` | 고침 | 상대 노드 "NODE-B Standby" · "▲ 저장 F: 88% · 보존 약 41일"(70%↑) 추가 · 기호 글리프 → 아이콘 · 겹치던 [시스템 상태] · 시각 · `?` 제거(주 창 끝 묶음이 보인다) |
| S1-17 | 서버 전환 배너 | 있음 | AppBar 아래 | 30 | NODE-B 로 전환 중… n초 · 영상 정지 · 조작 보류 → NODE-B 로 전환됨 · 시각 · 공백 구간 보기 | wb/wl/evt → okb/ln2/okt | ⟳ · ✓ 아이콘 | 있음(S1-17 서버 전환) | 고침 | 배너가 도구줄 안에서 보이지 않던 결함(숨긴 위젯을 도구줄이 다시 배치하지 않음) · 대상 노드 이름 · 링크 모양 · 여백 0 |
| S1-18 | 조작 잠금 | 있음 | AppBar 아래 | — | 조작 잠김 · 관제석 · 시각 · 비밀번호 · 잠금 해제 | acb · ac · act | 자물쇠 아이콘 없음 | 있음 | 남김 | login 화면 카드 — 덮개 띠가 도구줄 위에 겹침(캔버스는 밀어 냄) · 아이콘 이름 `lock`(리소스는 `lock-simple`). 화면 쪽 반응(흐림 · 잠김)은 고침 |
| S1-19 | 알람 조치 메모 창 | 없음 → 있음 | 가운데 | 424 | 알람 조치 · 시각 · 유형 · 카메라 · 결과 · 조치 메모(필수) · 알람 콘솔에서 열기 · 취소 · 확인 기록 | pn · ln3 · r-xl · 결과 세그먼트 bg/acb | ◆ 아이콘 · 오류 ✕ 아이콘 | 있음(S1-19) | 고침 | 전: 알람 콘솔(S16) 창으로 넘겼다. 이제 S1 안에서 메모 · 결과 기록 |

## 3. 화면 상태 대조표

| 상태(캔버스 '상태 보기') | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| 평상 | grab 처음 | 같음 | 고침 | img/live/Main-base-before.png → Main-base-after.png |
| 서버 전환 중 | `banner()->startSwitching("NODE-B")` | 같음 | 고침 | 배너 · 타일 T12 "확인 중" · 탭 바 "저장 대기 · 전환 뒤 전송" · 상태 표시줄 "✕ NODE-A 응답 없음 · ⟳ NODE-B 승격 중" · 메모 창 [확인 기록] 막힘 — Main-switching-after.png |
| 전환됨 | `banner()->finish("NODE-B")` | 같음 | 고침 | "✓ NODE-B 로 전환됨 · 시각 · 공백 구간 보기 ✕" · "✕ NODE-A 끊김 · ● NODE-B Active" — Main-done-after.png |
| 조작 잠금 | 의도 `session.controlLock {on:true}`(login 모듈) | 화면 쪽 같음 | 고침 | 도구줄 · 탭 바 · PTZ 흐림, [확인] → "잠김", 타일 T13 — Main-lock-after.png. 띠 겹침은 4절 |
| 빈 탭 | [+] | 같음 | 고침 | 지금 분할의 빈 칸 + 빈 탭 안내 — Main-empty-after.png |
| 알람 조치 메모 | 알람 행 [확인] | 같음 | 고침 | Main-memo-after.png. 캔버스의 어두운 막(scrim)은 디자인 시스템 11절("막을 쓰지 않는다")대로 두지 않음 |
| 되돌리기 토스트 | 빈 탭 [탭 닫기] | 위치 다름 | 남김 | 디자인 시스템 11절 "토스트 = 주 창 오른쪽 아래" — Main-toast-after.png |
| 라이트 테마 | `ThemeManager::setTheme(Light)` | 같음 | 같음 | Main-light-before.png · Main-light-after.png |
| 불러오는 중 · 오류 · 권한 없음 · 서버 준비 중 | 이벤트 · PTZ · 타임라인의 `ScreenState`(시험 EventPanelShowsServerPendingAndEmpty · PtzPanel…) | 해당 | 같음 | 403 → "권한: EVENT 필요" · 404 → 서버 준비 중 |
| 저장 실패 | 메모 창: 서버가 거절하면 메모 유지 + 원인 + 다시 시도 | 해당 | 고침 | MemoFallsBackToEventAckAndHandoverNeedsServer |

## 4. 핸들러 대조(Main.dc.html DCLogic)

| # | 캔버스 핸들러 | 바뀌는 상태 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|
| 1 | `setTheme`(AppBar on-theme) | theme | AppBar 테마 단추 → ThemeManager, 화면은 themeChanged 로 다시 칠함 | 공용(AppBar) | LiveGrab live-light · ToolbarPresetButtons… |
| 2 | `p.pick`(분할 프리셋 5) | preset | S1-03 → applyGridPreset · 켜짐 표시 | 됨 | PresetPickChangesActiveTabShape |
| 3 | `toggleRotation` | rotating · rotationLabel · rotationStatus | S1-05 → tab.rotation.toggle → "순환 중" · "다음 탭까지 n초" | 됨 | ToggleRotationShowsCountdown |
| 4 | `m.pick`(트리 지역/그룹/전체) | tree | camera_tree 모듈 | 다른 화면 카드(camera_tree) | — |
| 5 | `t.pick`(탭) | tab | QTabBar → setActiveTab · 그리드 교체 · 닫기 x 이동 | 됨 | TabPickSwitchesGridAndCloseButton |
| 6 | `addTab` | extraTab · tab=t5 · toast=false | [+] → "새 탭"(같은 분할) 활성 · 빈 탭 안내 | 됨 | AddTabCloseUndoAndHideToast |
| 7 | `closeTab`(빈 탭 [탭 닫기]) | extraTab=false · tab=t1 · toast=true | S1-13-close → 바로 저장 + 토스트 "'새 탭' 닫힘" | 됨(닫은 뒤 활성 = 이웃 탭, 캔버스는 첫 탭) | 같음 |
| 8 | `undoClose` | extraTab · tab=t5 · toast=false | 토스트 [되돌리기] · Ctrl+Z(live.undo) | 됨 | 같음 · ClosingTabPostsUndoToastThatRestoresIt |
| 9 | `hideToast` | toast=false | 토스트 ✕ — 되돌리지 않음 | 됨(kit Toast) | 같음 |
| 10 | `foClear` | fo=off | 배너 ✕ → 숨김 · 상태 표시줄 평상 | 됨 | FailoverSwitchingDoneAndClear |
| 11 | `openUnlock` | unlock=true | S1-18 비밀번호 칸(login 모듈은 처음부터 칸을 보인다) | 다른 화면 카드(login) | — |
| 12 | `closeUnlock` | unlock=false | login 모듈 | 다른 화면 카드(login) | — |
| 13 | `doUnlock` | lock=false | login 모듈이 해제 → 덮개 사라짐 → 라이브가 흐림 · 잠김을 되돌림 | 됨(화면 쪽 반응) | ControlLockDimsControlsAndRestores |
| 14 | `e.ack`(정보) | acked[i] | [확인] → POST /events/{id}/ack → "확인됨" · 미확인 n 감소 | 됨 | InfoAckShowsConfirmedNote · EventPanelLoadsAcks… |
| 15 | `e.ack`(알람) | memo=i · memoResult=done | [확인] → S1-19 메모 창(결과 = 조치 완료) | 됨 | AlarmAckOpensMemoAndCancelKeepsIt |
| 16 | `r.pick`(결과) | memoResult | 조치 완료 · 오경보 · 인계 세그먼트 | 됨 | 같음 · MemoFallsBack… |
| 17 | `memoCancel`(✕ · 취소) | memo=null | 닫기 — 보내지 않음, 행 [확인] 유지 | 됨 | AlarmAckOpensMemoAndCancelKeepsIt |
| 18 | `memoDone`(확인 기록) | acked[memo] · memo=null | 메모 필수 → POST /alarms/{id}/resolve {memo[, result:false_alarm]} · 인계 = POST /handovers · 알람 API 없으면 /events/{id}/ack {memo} → 행 "조치 기록" | 됨 | MemoDoneRequiresMemoThenResolves · MemoFallsBack… · MemoBlockedWhileSwitching |
| — | `dm.pick`(상태 보기) | 검토용 | 제품에 없음(캔버스도 "제품 화면에는 없습니다") | 해당 없음 | LiveGrab 이 상태마다 grab |

정리: 캔버스 핸들러 18개 중 이 화면 폴더 몫 14개 구현(2 · 3 · 5–10 · 13–18), 다른 화면 카드 몫 4개(1 AppBar · 4 camera_tree · 11 · 12 login).

## 5. 남긴 차이와 이유

| 요소 ID | 차이 | 이유 |
|---|---|---|
| S1-01 | 앱 이름 "Open NVR", 관제 센터 이름 없음 | 공용 부품 — AppBar |
| S1-08 | 도크 제목 줄 "카메라" 가 트리 머리와 겹쳐 두 번 · 필터 칩 글이 다름 | 다른 화면 카드(camera_tree) · 공용 부품 — MainWindow 도크 제목 |
| S1-10 · S1-12 | 좁은 칸 REC 글 생략 · 스트림 칩 해상도 · fps · 끊김 둘째 줄 · 서버 전환 중 끊긴 칸도 "정지 화면" | 공용 부품 — tile_widget |
| S1-13 | 빈 탭 카드 아이콘 없음 | 공용 부품 — grid_view 빈 탭 안내 |
| S1-18 | 잠금 띠가 도구줄 위에 겹침(캔버스는 아래로 밀어 냄) · 자물쇠 아이콘 안 보임(`lock` → 리소스 `lock-simple`) · 트리는 흐려지지 않음 | 다른 화면 카드 — login(LockManager) · camera_tree |
| 아래 타임라인 | 캔버스 S1 에는 없는 아래 레인 패널(라이브 작업 공간 하단) — 그리드가 그만큼 낮다 | 카드 정의(S1 = "… 아래 타임라인 …") · 이벤트 깃발 → 재생으로 가는 길. 접기는 공용 MainWindow 하단 패널 |
| S1-14 | 확인된 알람이라도 이 화면에서 기록한 것은 원래 심각도 표기 + "조치 기록"(캔버스 그대로), 서버에서 처리된 채 온 알람만 "✓ · 처리됨" | 서버 이벤트에 '처리됨' 심각도가 없다 |
| S1-14 | 이벤트 패널 머리의 닫기 x(캔버스에 없음) | Ctrl+E 로 접는 패널의 마우스 길 |
| S1-15 | "제어 중: 누구" 없음 | PTZ 잠금 · 우선순위는 서버 2단계 |
| S1-16 | "연결 n/N" = 이 화면 타일 기준(캔버스 = 전체 카메라) · 복제 지연 없음 | 서버 /system/health 에 연결 수 · 복제 지연이 아직 없다(생기면 같은 항목에 넣는다) |
| S1-09 | 탭 바 오른쪽 "자동 저장됨 14:31" 은 저장 뒤에만 · "저장 대기 1건" 의 건수 없음 | LayoutSync 가 건수를 주지 않는다 |
| S1-19 | 캔버스의 어두운 막 없음 | 디자인 시스템 11절 — 대화 상자가 떠도 영상 · 알람은 보여야 한다 |
| 토스트 | 그리드 아래 가운데 → 주 창 오른쪽 아래 | 디자인 시스템 11절(토스트 위치) — 공용 kit Toast |
| `closeTab` | 닫은 뒤 활성 = 이웃 탭(캔버스는 첫 탭) | LayoutModel::removeTab 규칙(공용) |

공용 변경 요청(이 카드는 고치지 않음):
- MainWindow: 도크 제목 줄을 화면이 머리를 직접 그리는 도크(cameraTree)에서는 숨길 수 있게(라이브의 events 도크처럼 setTitleBarWidget).
- tile_widget: 좁은 칸(≤ kCompactWidth)에서도 "REC" 글 유지(T1 기준 "● REC"), 스트림 칩 기본 "SUB" · 큰 칸 "MAIN · 자동"(캔버스 c.stream), 끊김 둘째 줄 "재연결 n회차 · n초 후", 서버 전환 중에도 끊긴 칸은 T4 유지.
- grid_view: 빈 탭 카드 아이콘(그리드 + 더하기 28px, tx4).
- login(LockManager): 조작 잠금 띠를 덮개로 겹치지 말고 도구줄 위 줄로 밀어 넣기(캔버스 S1-18) · 아이콘 이름 `lock-simple`.

## 6. 전후 이미지
- img/live/Main-base-before.png · Main-base-after.png
- img/live/Main-light-before.png · Main-light-after.png
- img/live/Main-switching-after.png · Main-done-after.png · Main-lock-after.png · Main-empty-after.png · Main-memo-after.png · Main-toast-after.png
  (전에는 배너가 보이지 않았고 메모 창 · 잠금 반응이 없어 before 가 없다)

## 7. 다룬 SB 흐름 · 시나리오(헤디드 — 이 카드에서는 돌리지 않음)
- SB2 화면 구성 — apps/nvr-client/e2e/scenarios/s1-live-sb2-tabs.json(분할 · 새 탭 · 순환 · 닫기 · 되돌리기)
- SB3 알람 처리 — apps/nvr-client/e2e/scenarios/s1-live-sb3-alarm-memo.json(의도 live.alarmMemo → 메모 필수 · 결과 · 서버 거절 시 유지 · 취소)
- SB8 유휴 → 조작 잠금 — apps/nvr-client/e2e/scenarios/s1-live-sb8-lock.json(잠금 반응 · 비밀번호 해제)
- 기존: s1-live-events · s1-live-preset · s1-live-tab-undo · s1-live-timeline-flag(그대로 맞는다 — objectName 바뀐 것 없음)
