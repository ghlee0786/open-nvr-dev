# S16 알람 콘솔 — 대조 기록

## 1. 기준
- 보드: Alarm.dc.html(canvas.json "S16 알람 콘솔 · 알람 처리") · 캔버스 1440×900 · 배율 1(클라이언트 PNG 96 dpi)
- 문서: 설계 문서 S16 표(S16-00 ~ S16-06) · S2-06 순환 규칙 · S3-05 알람 모니터 · 공통 규칙 · 화면 상태 6종 · 위험 동작 · 설계 결정 "알람 확인"(정보 이벤트만 한 번에 · 메모 필수 우회 경로 제거) / 디자인 시스템 2–4 · 6 · 11절 / PRD R15 · `/alarms` · `/handovers` · `GET /cameras`(recording_state) · SSE `recording_state`
- 클라이언트: 브랜치 `cs/s16-alarm`(client-batch e27a3c7 위). 대조 그림은 화면 없이(offscreen) 만든다 —
  `tests/screens_alarm/alarm_grab_test.cpp`(`NVR_GRAB_DIR` 있을 때만 돈다, 가짜 서버에 캔버스 처음 상태를 꾸밈):
  ```powershell
  $env:QT_QPA_FONTDIR="C:\Windows\Fonts"; $env:NVR_GRAB_DIR="<worktree 절대 경로>\data\grab\s16"; $env:NVR_GRAB_NAME="alarm-after3"
  ctest --test-dir build/check -C Release -R AlarmGrab
  powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board Alarm -Client data/grab/s16/alarm-after3.png -Out docs/designs/fidelity/img/alarm/Alarm-base-after.png
  ```
  (offscreen 은 기본 글꼴 폴더가 비어 한글이 □ 로 나온다 — `QT_QPA_FONTDIR` 로 Windows 글꼴을 준다.
  `NVR_GRAB_DIR` 이 상대 경로면 ctest 작업 폴더(build) 기준이라 저장이 실패한다 — 절대 경로로 준다.)
  grab 은 캔버스처럼 꾸민다: AppBar(관제센터 A · admin · 이벤트 검색 · 리소스 배지) · 서버 정수 id(231 → AL-0231) · S3-05 알람 모니터 = 셋째 모니터(SN3) · 관제석 2 · 인계 메모 표본 글 · c7 녹화 중.
  영상 칸: 반복 재생은 가짜 Media 서버(listen(0))로 티켓 HELLO → OPEN_PLAYBACK → STREAM_INFO + 키 프레임까지 보내 **재생 중** 상태로 만든 뒤 같은 슬롯에 캔버스 장면(펜스 · ROI · 사람) 프레임을, 라이브는 가짜 라이브 소스가 같은 장면(사람 x=250)을 넣는다 — 영상 위 표기(◆ 심각 이벤트 재생 · −5초 반복 · 02:41:13.000 ▶ · 라이브 · ● REC · 시각)를 실제 영상 위에서 본다.

## 2. 요소 대조표
| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| (AppBar) | 앱 상단 바 | 있음 | 맨 위 | 72(40+32) | 제품 이름 · 위치 · 리소스 배지 · 테마 · 사용자 ▾ / 메뉴 · 작업 공간 | 공용 AppBar | 공용 | — | 고침 | 3차: 알람 창 맨 위에 공용 `ui::AppBar` 를 싣는다(파일은 고치지 않음). 메뉴는 주 창 메뉴 항목 그대로, 작업 공간은 주 창을 따라가고 누르면 주 창을 그 작업 공간으로 앞에, 테마(setTheme) 는 AppBar 가, 사용자 메뉴에 [교대 인계] [로그아웃] |
| S16-00 | 머리 | 있음 | 같음(AppBar 아래) | 높이 ≈42 | ◆ 알람 콘솔 · 대기 n · 내 담당 n · 오늘 처리 n · ● 실시간 수신 · 순환 칩 · [라이브로] | bb 바탕 · bl 아래 선 · 대기 칩 rect/bl · 수신 okt | diamond-fill + "알람 콘솔", record-fill/circle + "실시간 수신/수신 중단 n초", arrows-clockwise + "전환 중" | 있음 2개 | 고침 | 3차: 수신 중단은 세션 전환만이 아니라 세션이 온라인이 아니거나 대기열을 받지 못하면(연결 실패) 켜지고 now() 로 초를 센다 · 순환 칩은 S2-06(멈춤 · 재개 n초 · 중 · 꺼짐 — 심각이 모두 닫히거나 입력 뒤 30초) |
| S16-00 소리 | 소리 아이콘 | 있음 | 같음(라이브로 왼쪽) | 30×30 고스트 | 접근 이름 "알람 소리 켜짐/꺼짐" | tx2 | 스피커 · 스피커 ✕ | — | 같음 | 아이콘은 화면 폴더에서 그린다(5절) · 3차: 시험용 속성 이름 icon → iconName(QAbstractButton::icon 과 겹쳐 값이 들어가지 않던 것) |
| (알림 띠) | 처리 알림 | 있음 | 머리 아래 | 줄 하나 | "✓ AL-0231 조치 완료 · 기록됨" 등 · ✕ | okb · okt | check-circle-fill + 글자 | — | 고침 | 3차: 서버 id 대신 알람 번호(alarmNumber — 서버 number · no, 정수 id 면 AL-0231) |
| S16-01 | 알람 대기열 | 있음 | 왼쪽 280 | 280 · 행 ≈66 | 대기열 n · 심각도 · 유형 ×N · ⇧ 상위 보고 · 카메라 · 위치 · 시각 · 대기 · 담당 | pn · ln(머리 아래 선 포함) · sel + ac 막대 · rec/ev/ac 막대 · 나 = acb/act | diamond-fill/triangle-fill/● 채운 원 | 있음 | 고침 | 3차: 순서 = 설계 문서대로 심각도 → 오래된 순(담당자 단계 뺌 — 그래서 캔버스 표본과 달리 더 오래된 AL-0232 가 위) · 행 높이 72 → 66(위아래 8 · 줄 사이 0) · 머리 아래 선 |
| S16-01 빈 | 처리 대기 알람 없음 | 있음 | 같음 | — | ✓ 처리 대기 알람 없음 · 오늘 처리 n | okt | check-circle-fill | — | 같음 | |
| S16-02 머리 | 알람 머리 | 있음 | 가운데 위 | — | 심각도 칩 · 유형 · 카메라 · 번호(mono, AL-0231) · 위치 · 시각 · 내용 · [담당하기] / "누구 처리 중" [가져오기] / 내 담당 칩 | bb/bl 칩 · acb/ac 내 담당 | diamond-fill + "심각" | — | 고침 | 3차: 번호 = alarmNumber |
| S16-02 영상 | 이벤트 재생 + 라이브 | 있음 | 두 칸 16:9 | 같음 | "◆ 심각 이벤트 재생 · −5초 반복" · "HH:MM:SS.000 ▶" / "라이브 · 카메라" · ● REC · 시각 | vbg · vrecl 3px 이중 · vov 글자 바탕 · vtx · vrec | 기호 + 글자 | — | 고침 | 3차: grab 에서 두 칸 모두 실제 영상(재생 중 · 라이브 프레임) 위에 표기를 확인 · ● REC 는 PRD `GET /cameras` 의 `recording_state` 와 SSE `recording_state {camera, state}` 만 읽는다(계약 밖 `recording` · `camera_id` 대체는 뺐다, gap · not_recording = REC 없음) |
| S16-02 인접 | 인접 카메라 | 있음 | 영상 아래 | 작은 버튼 | 알람 카메라 + nearby | 선택 = acb/ac/act | — | 있음 | 같음 | |
| S16-03 | 대응 절차 | 있음 | 가운데 아래 왼쪽 카드 | 반반 | 대응 절차 n/m · 항목 | pn · ln · r 8 · 빈 상자 tx3 · 체크 okt | ☐/☑ 직접 그린 상자(SopRow, role=checkbox) | 있음 | 같음 | |
| S16-04 | 처리 | 있음 | 가운데 아래 오른쪽 카드 | 반반 | 담당 전 "담당한 뒤 처리할 수 있습니다." / 조치 메모 · 필수 · 빠른 메모 · [조치 완료][오경보][상위 보고] … [다음 알람] | 메모 입력 = bg 바탕 · ln3 테두리 · r 6(오류 rec) · wb/wl 확인 | x-circle-fill + 메모 오류, triangle-fill + "오경보로 닫을까요?" | 있음 | 고침 | 3차: 메모 입력에 캔버스 .in 테두리 · 상위 보고도 메모 필수(PRD R15 · 설계 결정 "메모 필수 우회 경로 제거") — 메모가 없으면 보내지 않고 "✕ 조치 메모를 입력해야 닫을 수 있습니다", 툴팁 "상위 보고(메모 필수)" |
| S16-05 | 알람 화면 | 있음 | 오른쪽 280 위 | 280 | 알람 모니터 [모니터 n / 없음] · 그림 · 설명 · 모니터 배치 · 범례 3줄 | bg/ln2 세그먼트 · acb/act 선택 · bb/rec 그림 · 구역 아래 선 ln | 범례 기호 + 글자 | 있음 | 고침 | 3차: 알람 모니터 = S3-05 지정(client.ini `monitors/alarm_monitor` ScreenRef)을 지금 화면 목록에서 시리얼 → 이름 → 좌표로 찾는다(번호 = 찾은 위치). 지정 없음 = [지정 안 됨] 비활성 + "알람 모니터 지정 안 됨 · 주 창 위 팝업", 빠짐 = "알람 모니터 연결 안 됨 · 지금은 주 창 위 팝업" · 모니터 블록 · 범례 아래 선(캔버스 163 · 180행) |
| S16-06 | 교대 인계 | 있음 | 오른쪽 아래 | — | 미처리 n · 내 담당 n · 다음 근무자 · 인계 메모 · [인계] → 확인 → 완료 + [근무 일지 출력] | 입력 = bg · ln3 테두리 · r 6 · wb/wl 확인 · okt 완료 | triangle-fill · check-circle-fill | 있음 | 고침 | 3차: 다음 근무자 콤보 · 인계 메모에 .in 테두리 · grab 은 캔버스 표본 글 · 로그아웃 전 인계를 실제로 부르는 곳(알람 창 AppBar 사용자 메뉴 [로그아웃] · 전역 동작 alarm.logout / [교대 인계] · alarm.handover) · to_user 가 없으면 PRD 대로 `station` 을 보낸다 |

## 3. 화면 상태 대조표
캔버스 Alarm 보드에는 '상태 보기' 전환이 없다 — 설계 문서 공통 규칙의 6종을 클라이언트 시험으로 띄워 본다.

| 상태 | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 |
|---|---|---|---|---|
| 불러오는 중 | 첫 GET 전(`LoadingNoPermissionErrorAndRetry`) | 공용 ScreenState | 같음 | |
| 빈 상태 | 대기열이 비면(`EventFallbackGroupsAcksWithMemoAndEmptyState`) — 왼쪽 "✓ 처리 대기 알람 없음 · 오늘 처리 n", 가운데 "모든 알람을 처리했습니다" + [라이브로] [처리 내역 검색] | 캔버스 queueEmpty 와 같음 | 같음 | |
| 오류 | 처음: GET /alarms 500 → 카드 [다시 시도]. 받은 뒤: 직전 대기열을 흐리게(비활성) 두고 띠 + [다시 시도](`ErrorAfterLoadKeepsPreviousQueueDimmed`) | 공통 규칙 "직전 값 흐리게 유지" | 같음 | 3차: 시험 추가 |
| 권한 없음 | GET /alarms 403 → 권한 없음(EVENT) · 처리 403 → 띠 "권한: EVENT 필요" | 공용 | 같음 | |
| 서버 전환 중 | `setSwitching(true)` — 머리 "⟳ 전환 중" · "○ 수신 중단 n초" · 담당 · 처리는 모았다가 재로그인 뒤 보냄 · 인계 버튼 비활성 + 툴팁 | 도움말 문구대로 | 같음 | |
| (수신 중단) | 세션 전환이 아니어도 대기열을 받지 못하면(연결 실패) "○ 수신 중단 n초"(시계대로 오름) · 대기열은 마지막 값으로 정지(흐리게) · 다시 받으면 "● 실시간 수신"(`ReceivingStopsAndCountsWhenQueueUnreachable`) · 세션이 로그아웃 · 로그인 중이어도 수신 중단 | S16-00 "끊기면 ○ 수신 중단 n초, 대기열 정지" | 고침 | SSE 스트림만 조용히 멈추는 경우는 공용 SseClient 몫(5절) |
| 저장 실패 | POST 500 → 처리 카드 띠 "⚠ 저장 안 됨 · …" [다시 시도] [버리기], 메모 유지 · 인계 실패는 확인 단계에 원인 | 공통 규칙대로 | 같음 | |
| (서버 준비 중) | /alarms 404 → 이벤트 대체 모드(머리 "이벤트 대체" 칩 + 툴팁, 상위 보고 비활성 + 툴팁) · /alarms·/events 둘 다 404 → 서버 준비 중 카드 · /handovers 404 → 인계 확인에 "서버 준비 중" · [근무 일지 출력] 비활성 + 툴팁 | | 같음 | |

## 4. 핸들러(DCLogic) 대조 — 19개
| # | 핸들러 | 캔버스 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|
| 1 | q.pick | sel=x · memoErr · falseAsk 지움 · live=0 | 행 클릭 → `select()` | 됨 | HandlerPickRow(오경보 확인 · 인접 카메라 · 메모 오류를 켠 뒤 행을 눌러 셋 다 지워짐을 본다) |
| 2 | sp.pick | sops[id][i] 반전 | SopRow → `toggleSop()`, n/m 갱신 · resolve 본문 `sop` · 담당 전에도 체크 | 됨 | HandlerSopQuickMemoNearbyAndNext · HandlerClaimThenResolveNeedsMemo |
| 3 | qk.pick | memo += ", " + label · memoErr 지움 | `addQuickMemo()` | 됨 | HandlerSopQuickMemoNearbyAndNext |
| 4 | nb.pick | live=i(라이브 칸만) | `pickNearby()` | 됨 | HandlerSopQuickMemoNearbyAndNext |
| 5 | claim | owners[id]='나' | [담당하기] POST claim · [가져오기] 같은 claim(감사) | 됨 | HandlerClaimThenResolveNeedsMemo · TakeOverOthersAlarm |
| 6 | resolve | 메모 없으면 memoErr, 있으면 close | `closeSelected(Done)` → POST resolve {memo, sop} · 남은 첫 알람 · 토스트(AL 번호) · 오늘 처리 +1 | 됨 | HandlerClaimThenResolveNeedsMemo |
| 7 | askFalse | 메모 없으면 memoErr, 있으면 falseAsk | `askFalseAlarm()` | 됨 | HandlerFalseAlarmConfirmAndEscalateKeepsOwner |
| 8 | doFalse | close("… 오경보로 닫음 · 기록됨") | POST resolve {result:false_alarm} | 됨 | 같음 |
| 9 | cancelFalse | falseAsk=false | `cancelFalseAlarm()` | 됨 | 같음 |
| 10 | escalate | esc=true · 토스트 "… 상위 보고함 · 담당 유지" | POST escalate {memo} · 담당 유지 · ⇧. **메모 필수**(PRD R15 — 캔버스는 검사하지 않지만 PRD · 설계 결정이 우선, 자동 문구로 채우지 않는다) | 됨 | HandlerEscalateNeedsMemo · HandlerFalseAlarmConfirmAndEscalateKeepsOwner |
| 11 | next | 다음 대기 알람 · memoErr · falseAsk 지움 · live=0 | `selectNext()`(F12) | 됨 | HandlerSopQuickMemoNearbyAndNext(오경보 확인 · 메모 오류 · 인접 카메라를 켠 뒤 next) · Install… |
| 12 | closeToast | toast='' | 알림 띠 ✕ | 됨 | HandlerClaimThenResolveNeedsMemo |
| 13 | toggleSound | sound 반전 · 아이콘 · 접근 이름 | 머리 소리 버튼(ini 저장) | 됨 | HandlerSoundAndAlarmMonitor(꺼짐 · 다시 켬 · 아이콘 이름) |
| 14 | monSet | mon='mon3' | [모니터 n](S3-05 지정 모니터) · "모니터 n · 관제석 에 임시 레이어" · 빠짐/지정 없음이면 주 창 위 팝업 | 됨 | HandlerSoundAndAlarmMonitor(정확한 글 "모니터 3 · 관제석 2 에 임시 레이어") · AlarmMonitorFromS3Assignment · AlarmMonitorConnectedShowsStation |
| 15 | monNone | mon='none' | [없음] → "주 창 위 팝업" · 그림 팝업 | 됨 | HandlerSoundAndAlarmMonitor |
| 16 | hoAsk | ho='confirm' | [인계] → "▲ 누구에게 인계할까요?" · "내 담당 n건이 넘어가고 …" | 됨 | HandlerHandover |
| 17 | hoCancel | ho='idle' | [취소] | 됨 | HandlerHandover |
| 18 | hoDo | ho='done' · 토스트 "…에게 인계함 · 조작 잠금" | POST /handovers {to_user 또는 station, memo, alarm_ids} → 완료 · 토스트 · `session.controlLock{on:true}`. 실패면 확인 단계에 원인 | 됨 | HandlerHandover · UserMenuLogoutWaitsForHandover |
| 19 | setTheme | 테마 | 알람 창 AppBar 테마 세그먼트(다크 / 라이트) → ThemeManager → 콘솔 다시 칠함 | 됨 | HandlerSetThemeFromAppBar |

캔버스 핸들러 밖에서 더한 것(설계 문서 · SB 근거): 반복 재생 상태(ReplayPaneAsksWindowAndShowsState · AlarmReplayTest 5건) · PLAYBACK 없는 EVENT 사용자 구간 제한(ReplayPaneLimitsEventOnlyUserToAlarmWindow — limit=alarm · within_hours=24 · 60초 이하) · ● REC(RecBadgeFollowsRecordingState) · 순환 칩 S2-06(RotationChipFollowsLayoutModel — 멈춤 → 심각 닫힘 → 재개 30초 → 20초 → 입력하면 다시 30초 → 순환 중) · 로그아웃 전 인계(LogoutWaitsForHandover · UserMenuLogoutWaitsForHandover · Install… 의 alarm.handover/alarm.logout 동작) · 모두 확인은 ● 보통만(AckAllOnlyInfoAlarmsWithImpactAndSecondConfirm).

## 5. 남긴 차이와 이유
| 요소 ID | 차이 | 이유 |
|---|---|---|
| (AppBar) 리소스 배지 | 알람 창 AppBar 의 CPU · GPU … 는 "—"(grab 은 캔버스 값을 넣었다) · 위치(crumb)가 비어 있다 | 표본(sysmon)은 조립이 주 창 AppBar 에만 잇는다 — 공용 요청: 표본 신호를 ScreenContext 로 내거나 AppBar 가 스냅샷을 다른 AppBar 로 넘기게. 제품 이름(Open NVR vs 캔버스 NVR Client)도 공용 |
| S16-00 순환 칩 | S2-06 규칙(미처리 심각 → 멈춤, 심각이 닫히거나 입력 뒤 30초 → 재개)을 콘솔이 계산한다. 라이브의 TabRotation 은 아직 30초 규칙이 없고 상태를 밖에 내지 않아, 실제 순환과 어긋날 수 있다 | 공용(screens/live 의 TabRotation) 요청: 30초 입력 규칙 · 미처리 심각 판정을 알람과 같게 하고 상태(꺼짐 · 멈춤 · 재개 n초 · 중)를 LayoutModel 이나 ScreenContext 로 낸다 — 그러면 칩은 그 값을 읽는다 |
| S16-00 수신 중단 | 세션이 온라인이 아님 · 대기열 연결 실패에는 켜지지만, SSE 스트림만 열린 채 조용히 멈춘 경우(5초 keepalive 무수신, PRD R7.7)는 아직 모른다 | 공용 SseClient 에 5초 keepalive 감시 · SessionManager 에 "SSE 수신 중/끊김" 신호가 없다 — 공용 요청 |
| S16-01 정렬 | 설계 문서대로 심각도 → 오래된 순 — 캔버스 표본(a1 내 담당이 더 오래된 a2 위)과 첫 두 줄 순서가 다르다 | 설계 문서 S16-01 표가 기준(검토 지적) |
| S16-02 영상 | grab 의 두 칸은 시험 프레임(캔버스 장면)이다 — 실제 영상은 실서버 E2E 몫 | 반복 재생 경로(가짜 Media 서버 → 재생 중)와 라이브 슬롯 경로는 grab 에서 실제로 탄다 |
| S16-02 ● REC | 계약 그대로(`GET /cameras` recording_state · SSE recording_state) — 서버가 아직 recording_state 를 내지 않으면 보이지 않는다 | 서버 구현 몫(PRD 1509 · 1612행) |
| S16-04 상위 보고 | 캔버스 escalate 는 메모 검사가 없지만 클라이언트는 메모 필수 | PRD R15 · 설계 결정 "메모 필수 규칙의 우회 경로 제거"가 우선 |
| 모두 확인(alarm.ack_all) | 캔버스 · S16 표에 없는 동작 — ● 보통(정보) 알람만 담당, ◆ ▲ 는 하나씩(영향 범위 · 사유 · 2차 확인) | 기본 동작(공용 ActionRegistry)에 이미 있다 — 설계 결정 "정보 이벤트만 한 번에 확인"으로 범위를 좁혔다. 없애려면 공용 결정 |
| S16-05 관제석 이름 | client.ini `station/name`(없으면 PC 이름) | 공용 설정에 관제석 이름이 없다 — 공용 요청(S3 · 설정) |
| S16-06 다음 근무자 | 목록은 GET /api/v1/users(권한 없으면 "이 관제석의 다음 근무자" 하나 → station 으로 보냄) | 서버에 관제 조 정보가 없다 |
| S16-06 로그아웃 전 인계 | 알람 창 AppBar 사용자 메뉴 · 전역 동작(명령 팔레트)이 alarm.logout · alarm.handover 를 부른다. 주 창 AppBar 사용자 메뉴에는 아직 로그아웃 항목 자체가 없다 | 공용 요청: 주 창 사용자 메뉴(setUser · 로그아웃 · 교대 인계)가 같은 의도를 부르게 |
| S16-06 근무 일지 출력 | 비활성 + 툴팁 "서버 준비 중" | 캔버스에도 동작 없음 · 서버 근무 일지 API 없음 |
| 소리 아이콘 | 스피커 아이콘을 화면 폴더에서 직접 그린다 | res/icons 에 speaker-high · speaker-slash 없음 — 공용 부품 요청 |
| 알람 번호 | 서버 `number` · `no` 가 있으면 그것, 없으면 정수 id 를 AL-0000 꼴로, 그 밖은 id | PRD alarms 표에 번호 칸이 없다 — 서버 계약 추가 요청 |
| 선택 필드 | alarm 행의 `summary` · `sop`(또는 `sop_json`) · `nearby_camera_ids` · `quick_memos`, camera 의 `location` 을 읽는다(없으면 비우거나 기본값) | PRD 알람 표는 `sop_json` 만 있다 — 서버 계약 추가 요청 |

## 6. 전후 이미지
- img/alarm/Alarm-base-before.png — 재시도분 구현(탭 · 오른쪽 처리 패널 · SOP/인계/알람 모니터 없음)
- img/alarm/Alarm-base-after.png — 3차 대조 뒤: AppBar 를 얹어 세로 위치가 캔버스와 맞고, 영상 두 칸에 장면 · 표기, 메모 · 콤보 입력 테두리, 오른쪽 구역 선 · 대기열 머리 선, 행 높이 66, 인계 메모 표본 글. 남은 차이는 5절(대기열 첫 두 줄 순서 · 배지 표본 · 제품 이름)

## 7. 다룬 SB 흐름 · 시나리오(헤디드, 돌리지 않음)
- SB3(알람 처리 컷) — apps/nvr-client/e2e/scenarios/s16-alarm.json: q.pick · claim · resolve(memoErr) · qk.pick · askFalse/cancelFalse · resolve · closeToast · toggleSound · monNone/monSet(S3-05 지정이 없으면 [지정 안 됨] 그대로 — 상태만 기록) · hoAsk/hoCancel
- SB14(교대 인계 첫 컷) — apps/nvr-client/e2e/scenarios/s16-sb14-handover.json: 담당 → 인계 메모 → 확인 → 인계 확정(서버 준비 중 원인) → alarm.logout(담당 남음 → "인계한 뒤 로그아웃" 띠) → [로그아웃 취소]

## 8. 시험
- `ctest --test-dir build/check -C Release -R "AlarmConsoleTest|AlarmLogic|AlarmReplayTest|AlarmGrab"` — 52건 중 51건 통과 · AlarmGrab 1건 건너뜀(`NVR_GRAB_DIR` 없을 때). `NVR_GRAB_DIR` 를 주면 AlarmGrab 도 통과(위 1절).
