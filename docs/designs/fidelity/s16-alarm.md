# S16 알람 콘솔 — 대조 기록

## 1. 기준
- 보드: Alarm.dc.html(canvas.json "S16 알람 콘솔 · 알람 처리") · 캔버스 1440×900 · 배율 1(클라이언트 PNG 96 dpi)
- 문서: 설계 문서 S16 표(S16-00 ~ S16-06) · 공통 규칙 · 화면 상태 6종 · 위험 동작 / 디자인 시스템 2–4 · 6 · 11절 / PRD R15 · `/alarms` · `/handovers`
- 클라이언트: 브랜치 `cs/s16-alarm`(client-batch e27a3c7 위). 대조 그림은 화면 없이(offscreen) 만든다 —
  `tests/screens_alarm/alarm_grab_test.cpp`(`NVR_GRAB_DIR` 있을 때만 돈다, 가짜 서버에 캔버스 처음 상태를 꾸밈):
  ```powershell
  $env:QT_QPA_FONTDIR="C:\Windows\Fonts"; $env:NVR_GRAB_DIR="<worktree 절대 경로>\data\grab\s16"; $env:NVR_GRAB_NAME="alarm-after"
  ctest --test-dir build/check -C Release -R AlarmGrab
  powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board Alarm -Client data/grab/s16/alarm-after.png -Out docs/designs/fidelity/img/alarm/Alarm-base-after.png
  ```
  (offscreen 은 기본 글꼴 폴더가 비어 한글이 □ 로 나온다 — `QT_QPA_FONTDIR` 로 Windows 글꼴을 준다.
  `NVR_GRAB_DIR` 이 상대 경로면 ctest 작업 폴더(build) 기준이라 저장이 실패한다 — 절대 경로로 준다.)
  grab 은 캔버스처럼 알람 모니터 3 · 관제석 2 · c7 녹화 중으로 꾸민다(반복 재생 엔드포인트는 답하지 않음 = "재생 준비 중…").

## 2. 요소 대조표
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S16-00 | 머리 | 있음 | 같음 | 높이 ≈42 | ◆ 알람 콘솔 · 대기 n · 내 담당 n · 오늘 처리 n · ● 실시간 수신 · 순환 칩 · [라이브로] | bb 바탕 · bl 아래 선 · 대기 칩 rect/bl · 수신 okt | diamond-fill + "알람 콘솔", record-fill/circle + "실시간 수신/수신 중단 n초", arrows-clockwise + "전환 중" | 있음 2개(머리 · 순환 재개 조건) | 고침 | 전: tb 바탕 · [모두 확인] 버튼 · 순환 칩 · 소리 아이콘 없음. 모두 확인은 동작(alarm.ack_all)으로만 남김(캔버스에 없음). 2차: 순환 칩이 레이아웃 탭 순환(LayoutModel)을 따른다 — 꺼짐 · 중 · 멈춤(켜짐 + pause_on_event + 미처리 심각) |
| S16-00 소리 | 소리 아이콘 | 있음 | 같음(라이브로 왼쪽) | 30×30 고스트 | 접근 이름 "알람 소리 켜짐/꺼짐" | tx2 | 스피커 · 스피커 ✕ | — | 고침 | 전: 오른쪽 패널 체크박스 2개(소리 · 깜빡임). 깜빡임은 UI 없이 설정(ini)으로만. 2차: 캔버스 SVG(soundOn/soundOff, stroke 2) 그대로 |
| (알림 띠) | 처리 알림 | 있음 | 머리 아래 | 줄 하나 | "✓ AL-… 조치 완료 · 기록됨" 등 · ✕ | okb · okt | check-circle-fill + 글자 | — | 고침 | 전: 오른쪽 아래 공용 토스트(kit::Toast) |
| S16-01 | 알람 대기열 | 있음 | 왼쪽 280 | 280(전 400) | 대기열 n · 심각도 · 유형 ×N · ⇧ 상위 보고 · 카메라 · 위치 · 시각 · 대기 · 담당 | pn · ln · sel + ac 막대 · rec/ev/ac 막대 · 나 = acb/act | diamond-fill/triangle-fill/● 채운 원 + 심각/높음/보통 | 있음 | 고침 | 전: [대기열 · 처리 내역] 탭(캔버스에 없음) — 처리 내역은 빈 상태의 [처리 내역 검색] → 이벤트 검색(S6). 2차: 순서 = 심각도 → 내 담당 · 미배정 · 다른 사람 → 오래된 순(캔버스 순서와 같음, 담당하면 다시 정렬) · ⇧ 는 서버 state escalated 만(캔버스 AL-0224 미배정 9분에 ⇧ 없음) · ● 보통은 채운 원 |
| S16-01 빈 | 처리 대기 알람 없음 | 있음 | 같음 | — | ✓ 처리 대기 알람 없음 · 오늘 처리 n | okt | check-circle-fill | — | 고침 | |
| S16-02 머리 | 알람 머리 | 있음 | 가운데 위 | — | 심각도 칩 · 유형 · 카메라 · 번호(mono) · 위치 · 시각 · 내용 · [담당하기] / "누구 처리 중" [가져오기] / 내 담당 칩 | bb/bl 칩 · acb/ac 내 담당 | diamond-fill + "심각" | — | 고침 | 전: 담당 버튼이 오른쪽 처리 패널에 "확인" 이름으로 |
| S16-02 영상 | 이벤트 재생 + 라이브 | 있음 | 두 칸 16:9 | 같음 | "◆ 심각 이벤트 재생 · −5초 반복" · "HH:MM:SS.000 ▶" / "라이브 · 카메라" · 시각 | vbg · vrecl 3px 이중 · vov 글자 바탕 · vtx · vrec | 기호 + 글자 · ● REC | — | 고침 | 전: 라이브 한 칸 + [이벤트 재생 · −5초] 버튼. 재생 칸을 누르면 재생 화면(S4). 2차: 왼쪽 칸이 AlarmReplay 로 −5초 ~ 구간 끝(서버 구간 · 없으면 +30초 · 최대 60초)을 반복 재생(media-endpoint mode=alarm_replay&event= → 모르면 playback), 상태 글(준비 중 · 녹화 없음 · 권한 없음 · 서버 준비 중) · 라이브 칸 ● REC(카메라 recording_state · SSE recording_state) · 재생 화면 의도에 from/to/alarm_id · PLAYBACK 없으면 limit=alarm |
| S16-02 인접 | 인접 카메라 | 있음 | 영상 아래 | 작은 버튼 | 알람 카메라 + nearby | 선택 = acb/ac/act | — | 있음 | 고침 | |
| S16-03 | 대응 절차 | 있음 | 가운데 아래 왼쪽 카드 | 반반 | 대응 절차 n/m · 항목 | pn · ln · r 8 · 빈 상자 tx3 · 체크 okt · 체크한 글 tx2 | ☐/☑ 직접 그린 상자(SopRow, role=checkbox) | 있음 | 고침 | 전: 없음. 2차: QCheckBox → SopRow(캔버스 모양), 담당 전에도 체크(캔버스 sp.pick) |
| S16-04 | 처리 | 있음 | 가운데 아래 오른쪽 카드 | 반반 | 담당 전 "담당한 뒤 처리할 수 있습니다." / 조치 메모 · 필수 · 빠른 메모 · [조치 완료][오경보][상위 보고] … [다음 알람] | rect 필수 · 오류 입력 테두리 rec · wb/wl 확인 | x-circle-fill + 메모 오류, triangle-fill + "오경보로 닫을까요?" | 있음 | 고침 | 전: 오른쪽 패널 · 빠른 메모 없음 · 툴팁에 F9/F10/F12 없음 |
| S16-05 | 알람 화면 | 있음 | 오른쪽 280 위 | 280 | 알람 모니터 [모니터 n | 없음] · 그림 · 설명 · 모니터 배치 · 범례 3줄 | bg/ln2 세그먼트 · acb/act 선택 · bb/rec 그림 | 범례 기호 + 글자 | 있음 | 고침 | 전: "알람 표시" 체크박스. 2차: 연결되면 "모니터 n · 관제석 에 임시 레이어"(관제석 = client.ini station/name → PC 이름) |
| S16-06 | 교대 인계 | 있음 | 오른쪽 아래 | — | 미처리 n · 내 담당 n · 다음 근무자 · 인계 메모 · [인계] → 확인 → 완료 + [근무 일지 출력] | wb/wl 확인 · okt 완료 | triangle-fill · check-circle-fill | 있음 | 고침 | 전: 없음. 2차: 확인 · 완료 문구는 사람 이름("박야간에게 인계할까요?") · 담당이 남은 채 로그아웃(의도 alarm.logout)이면 wb 띠 "담당 알람 n건이 남아 있습니다 — 인계한 뒤 로그아웃합니다" [로그아웃 취소], 인계가 끝나면 로그아웃 · 의도 alarm.handover = 인계 메모로 |

## 3. 화면 상태 대조표
캔버스 Alarm 보드에는 '상태 보기' 전환이 없다 — 설계 문서 공통 규칙의 6종을 클라이언트 시험으로 띄워 본다.

| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 |
|---|---|---|---|---|
| 불러오는 중 | 첫 GET 전(`LoadingNoPermissionErrorAndRetry`) | 공용 ScreenState | 같음 | |
| 빈 상태 | 대기열이 비면(`EventFallbackGroupsAcksWithMemoAndEmptyState`) — 왼쪽 "✓ 처리 대기 알람 없음 · 오늘 처리 n", 가운데 "모든 알람을 처리했습니다" + [라이브로] [처리 내역 검색] | 캔버스 queueEmpty 와 같음 | 고침 | 전: ScreenState 빈 카드(왼쪽만) |
| 오류 | GET /alarms 500 → [다시 시도] | 공용 | 같음 | |
| 권한 없음 | GET /alarms 403 → 권한 없음(EVENT) · 처리 403 → 띠 "권한: EVENT 필요" | 공용 | 같음 | |
| 서버 전환 중 | `setSwitching(true)` — 머리 "⟳ 전환 중" · "○ 수신 중단 n초" · 담당 · 처리는 모았다가 재로그인 뒤 보냄 · 인계 버튼 비활성 + 툴팁 | 도움말 문구대로 | 고침 | 인계 잠금 추가 |
| 저장 실패 | POST 500 → 처리 카드 띠 "⚠ 저장 안 됨 · …" [다시 시도] [버리기], 메모 유지 · 인계 실패는 확인 단계에 원인 | 공통 규칙대로 | 같음 | |
| (서버 준비 중) | /alarms 404 → 이벤트 대체 모드(머리 "이벤트 대체" 칩 + 툴팁, 상위 보고 비활성 + 툴팁) · /alarms·/events 둘 다 404 → 서버 준비 중 카드 · /handovers 404 → 인계 확인에 "서버 준비 중" · [근무 일지 출력] 비활성 + 툴팁 | | 같음 | |

## 4. 핸들러(DCLogic) 대조 — 19개
| # | 핸들러 | 캔버스 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|
| 1 | q.pick | sel=x · memoErr · falseAsk 지움 · live=0 | 행 클릭 → `select()` | 됨 | HandlerPickRow |
| 2 | sp.pick | sops[id][i] 반전 | SopRow → `toggleSop()`, n/m 갱신 · resolve 본문 `sop` 로 보냄 · 담당 전에도 체크(캔버스대로) | 됨 | HandlerSopQuickMemoNearbyAndNext · HandlerClaimThenResolveNeedsMemo |
| 3 | qk.pick | memo += ", " + label · memoErr 지움 | `addQuickMemo()`(서버 quick_memos 또는 유형별 기본) | 됨 | HandlerSopQuickMemoNearbyAndNext |
| 4 | nb.pick | live=i(라이브 칸만) | `pickNearby()` | 됨 | HandlerSopQuickMemoNearbyAndNext |
| 5 | claim | owners[id]='나' | [담당하기] POST claim · [가져오기] 같은 claim(감사) | 됨 | HandlerClaimThenResolveNeedsMemo · TakeOverOthersAlarm |
| 6 | resolve | 메모 없으면 memoErr, 있으면 close | `closeSelected(Done)` → POST resolve {memo, sop} · 남은 첫 알람 · 토스트 · 오늘 처리 +1 | 됨 | HandlerClaimThenResolveNeedsMemo |
| 7 | askFalse | 메모 없으면 memoErr, 있으면 falseAsk | `askFalseAlarm()` | 됨 | HandlerFalseAlarmConfirmAndEscalateKeepsOwner |
| 8 | doFalse | close("… 오경보로 닫음 · 기록됨") | POST resolve {result:false_alarm} | 됨 | 같음 |
| 9 | cancelFalse | falseAsk=false | `cancelFalseAlarm()` | 됨 | 같음 |
| 10 | escalate | esc=true · 토스트 "… 상위 보고함 · 담당 유지" | POST escalate {memo} · 담당 유지 · ⇧. 메모가 없어도 보낸다(캔버스대로 — 서버 memo 칸은 "상위 보고(메모 없음)") | 됨 | 같음 · HandlerEscalateWithoutMemo |
| 11 | next | 다음 대기 알람 · live=0 | `selectNext()`(F12) | 됨 | HandlerSopQuickMemoNearbyAndNext · Install… |
| 12 | closeToast | toast='' | 알림 띠 ✕ | 됨 | HandlerClaimThenResolveNeedsMemo |
| 13 | toggleSound | sound 반전 · 아이콘 · 접근 이름 | 머리 소리 버튼(ini 저장) | 됨 | HandlerSoundAndAlarmMonitor |
| 14 | monSet | mon='mon3' | [모니터 n] (ini alarm/monitor_on) · "모니터 n · 관제석 에 임시 레이어" · 연결 안 되면 "연결 안 됨 · 주 창 위 팝업" | 됨 | HandlerSoundAndAlarmMonitor · AlarmMonitorNumberFromSettings · AlarmMonitorConnectedShowsStation |
| 15 | monNone | mon='none' | [없음] → "주 창 위 팝업" · 그림 팝업 | 됨 | HandlerSoundAndAlarmMonitor |
| 16 | hoAsk | ho='confirm' | [인계] → "▲ 누구에게 인계할까요?" · "내 담당 n건이 넘어가고 …" | 됨 | HandlerHandover |
| 17 | hoCancel | ho='idle' | [취소] | 됨 | HandlerHandover |
| 18 | hoDo | ho='done' · 토스트 "…에게 인계함 · 조작 잠금" | POST /handovers {to_user, memo, alarm_ids} → 완료 · 토스트 · `session.controlLock{on:true}` 의도. 실패면 확인 단계에 원인 | 됨 | HandlerHandover |
| 19 | setTheme | 테마 | AppBar(공용) — 이 화면은 themeChanged 에 다시 칠함 | 공용 | — |

캔버스 핸들러 밖에서 더한 것(설계 문서 · SB 근거): 반복 재생 상태(ReplayPaneAsksWindowAndShowsState · AlarmReplayTest 5건) · ● REC(RecBadgeFollowsRecordingState) · 순환 칩(RotationChipFollowsLayoutModel) · 로그아웃 전 인계(LogoutWaitsForHandover · 의도 alarm.logout/alarm.handover).

## 5. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| (AppBar) | 캔버스는 위에 AppBar(72)가 있고 클라이언트 그림에는 없다 — 그래서 아래 내용이 72 위로 올라가 있다 | 공용 부품 — 알람 콘솔은 "창" 메뉴의 별도 창(도구 창)이라 AppBar 를 싣지 않는다. 주 창 안 표시로 바꿀지는 공용 결정 |
| S16-00 순환 칩 | 캔버스는 늘 "순환 멈춤" · 클라이언트는 레이아웃 순환 상태대로 "순환 꺼짐 · 중 · 멈춤" | 실제 상태를 보인다(캔버스는 알람이 있는 한 장면). LayoutModel 은 ScreenContext.model 로 받는다 |
| S16-02 이벤트 재생 | grab 에서는 영상 대신 "재생 준비 중…" | 가짜 서버 · 녹화 원본 없음 — 반복 재생 자체는 AlarmReplayTest(가짜 Media 서버)로 확인. 서버에 mode=alarm_replay 가 없으면 playback 으로(PLAYBACK 권한 필요) |
| S16-02 라이브 영상 | grab 에서는 "영상 없음" | 가짜 서버 · 라이브 원본 없음(실서버 E2E 몫) |
| S16-02 ● REC | 카메라 목록 `recording_state`(또는 `recording`) · SSE `recording_state` 를 읽는다 | PRD 카메라 목록에 녹화 상태 칸이 아직 없다 — 서버 계약 추가 요청(없으면 REC 를 보이지 않음) |
| S16-01 정렬 | 설계 문서 S16-01 은 "심각도 → 오래된 순" 뿐 · 클라이언트는 그 사이에 담당(내 담당 → 미배정 → 다른 사람)을 넣었다 | 캔버스 표본 순서(a1 내 담당이 더 오래된 a2 위, 김관제 담당 a4 가 아래)를 따른다 — 설계 문서 표에 한 줄 보탤 것을 요청 |
| S16-04 상위 보고 | 메모 없이도 보내고 서버 memo 에 "상위 보고(메모 없음)" | 캔버스 escalate 는 메모 검사 없음 · PRD `/escalate {memo}` 칸은 채운다 |
| S16-05 모니터 번호 | client.ini `alarm/monitor`(없으면 마지막 모니터) · 관제석 = client.ini `station/name`(없으면 PC 이름) | S3-05 알람 모니터 지정 · 관제석 이름이 아직 공용 설정에 없다 — 공용 부품 요청 |
| S16-06 다음 근무자 | 목록은 GET /api/v1/users(권한 없으면 "이 관제석의 다음 근무자" 하나) · 확인 문구는 표시 이름의 사람 부분(없으면 사용자 id) | 서버에 관제 조 정보가 없다 |
| S16-06 로그아웃 전 인계 | 의도 alarm.logout 을 부르는 곳이 아직 없다 | 공용(AppBar 사용자 메뉴 로그아웃 · "교대 인계")이 alarm.logout · alarm.handover 를 부르도록 요청 |
| S16-06 근무 일지 출력 | 비활성 + 툴팁 "서버 준비 중" | 캔버스에도 동작 없음 · 서버 근무 일지 API 없음 |
| 소리 아이콘 | 스피커 아이콘을 화면 폴더에서 직접 그린다 | res/icons 에 speaker-high · speaker-slash 없음 — 공용 부품 요청 |
| 선택 필드 | alarm 행의 `summary` · `sop`(또는 `sop_json`) · `nearby_camera_ids` · `quick_memos`, camera 의 `location` 을 읽는다(없으면 비우거나 기본값) | PRD 알람 표는 `sop_json` 만 있다 — 서버 계약 추가 요청 |

## 6. 전후 이미지
- img/alarm/Alarm-base-before.png — 재시도분 구현(탭 · 오른쪽 처리 패널 · SOP/인계/알람 모니터 없음)
- img/alarm/Alarm-base-after.png — 2차 대조 뒤(● 보통 원 · SOP 상자 · 담당 순 정렬 · ● REC · 모니터 3 · 관제석 2 · 캔버스 소리 아이콘). 남은 큰 차이는 AppBar(공용)뿐

## 7. 다룬 SB 흐름 · 시나리오(헤디드, 돌리지 않음)
- SB3(알람 처리 컷) — apps/nvr-client/e2e/scenarios/s16-alarm.json: q.pick · claim · resolve(memoErr) · qk.pick · askFalse/cancelFalse · resolve · closeToast · toggleSound · monNone/monSet · hoAsk/hoCancel
- SB14(교대 인계 첫 컷) — apps/nvr-client/e2e/scenarios/s16-sb14-handover.json: 담당 → 인계 메모 → 확인 → 인계 확정(서버 준비 중 원인) → alarm.logout(담당 남음 → "인계한 뒤 로그아웃" 띠) → [로그아웃 취소]

## 8. 시험
- `ctest --test-dir build/check -C Release -R "AlarmConsoleTest|AlarmLogic|AlarmReplayTest|AlarmGrab"` — 45건 통과(오프스크린, AlarmGrab 은 `NVR_GRAB_DIR` 없으면 건너뜀).
