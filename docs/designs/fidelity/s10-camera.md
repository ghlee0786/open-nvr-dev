---
kind: fidelity
title: S10 카메라 설정 · S22 프라이버시 마스킹 — 와이어프레임 대조표
created: 2026-10-25
card: s10-camera
screens: [S10, S22]
wireframes: [docs/designs/wireframes/CameraSettings.dc.html, docs/designs/wireframes/Privacy.dc.html]
code: apps/nvr-client/src/screens/camera_settings
tests: apps/nvr-client/tests/screens_camera_settings
---
# S10 카메라 설정 · S22 프라이버시 마스킹 — 와이어프레임 대조표

기준: 와이어프레임 `CameraSettings.dc.html` · `Privacy.dc.html`(모양 + DCLogic 핸들러), canvas.json 메모 `n_s10` · `n_s22`,
[스토리보드 문서](../2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md) S10 · S22 표, [디자인 시스템](../2026-10-24-nvr-디자인-시스템.md),
[PRD](../../prds/2026-10-23-nvr-요구사항-및-아키텍처.md) R5.3 · R6 · R8.10 · R15.

## 비교 이미지 만드는 법

```powershell
# 1) offscreen 1440×900 grab(가짜 서버 데이터로 캔버스 처음 상태를 맞춘다) — NVR_FIDELITY_DIR 이 있을 때만 PNG 를 쓴다
$env:NVR_FIDELITY_DIR = "build/check/fidelity"; $env:QT_QPA_PLATFORM = "offscreen"
$env:QT_QPA_FONTDIR = "<Pretendard · 맑은 고딕 TTF 를 모은 폴더>"   # offscreen 은 시스템 글꼴을 못 찾아 □ 로 그린다
ctest --test-dir build/check -C Release -R CameraSettingsFidelity
# 2) 캔버스와 나란히
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board CameraSettings -Client build/check/fidelity/s10-camera.png
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board CameraSettings -Client build/check/fidelity/s10-camera-sec.png -State '{"page":"sec","basic":true}'
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board Privacy -Client build/check/fidelity/s22-privacy.png
```

grab 시험: `tests/screens_camera_settings/camera_settings_fidelity_test.cpp`(`CameraSettingsFidelity.GrabS10` · `GrabS22`).

## 고치기 전 → 고친 뒤(요약)

| 구역 | 고치기 전 | 고친 뒤 |
|---|---|---|
| 왼쪽 | 카메라 목록(검색 + 목록 220px) | 설정 메뉴 `CameraNav`(카메라 7 · 시스템 4, 고른 항목 3px ac 막대 · sel · 600) — 와이어프레임 nav 와 같은 항목 |
| 카메라 고르기 | 왼쪽 목록 | 경로 칸 `설정 › 카메라 › <지역 경로> › [카메라 ▾]`(GET /regions 로 지역 이름) · `?` 는 이름 바로 뒤 |
| 묶음 | 일반 · 보안 카드가 아래에 늘 보임 | `n.pick` 으로 스트림 · 녹화 / 보안 · 계정 / 일반 · 장치 묶음 전환(와이어프레임 `page` 상태) |
| 머리 카드 | [스트림 진단] [PTZ · 마스킹] [장치 교체] | [⇄ 장치 교체] 하나(진단 · PTZ 는 설정 메뉴로) |
| 채널 | 사다리 표만 · 빠른 시작 없음 | 사다리 1분할 줄 스위치 · 빠른 시작 스위치 · 전송 구획(같은 줄) |
| 녹음 | [해제 요청…] 늘 비활성 | 해제 요청 대화 상자(근거 · 사유 · 비밀번호 재확인 · 시스템관리자 승인 후 적용) |
| 이중 녹화 | 체크박스 | 스위치(34×20) |
| 이벤트 저장 | 글자(대상 id) | 대상 고르기(GET /storage/event-targets) + "▲ 업로드 대기 n · 재시도 중" 링크(→ 저장소) |
| 보안 · 계정 | Basic 허용 비활성 체크박스 | Basic 허용 스위치 · "⚠ 허용 · 평문 자격 증명" · 인증 방식 "Digest · Basic" · ▲ 경고 띠 |
| S22 왼쪽 | 없음 | 같은 설정 메뉴(PTZ · 마스킹 고름) |
| S22-06 | 없음 | ▲ 해상도 바뀜 a → b · 마스크 위치 확인 전 · 내보내기 막힘 + [위치 확인 완료] |
| S22 지우기 | "지우기" 글자 단추 | 휴지통 고스트 아이콘 단추(접근 이름 · 툴팁 Del) |
| S22 적용 범위 | 체크박스 | 스위치 + 이름, 원본에 입히기는 둘째 줄 오른쪽 |
| S22 마스크 목록 | "이름 · 종류" 한 줄 글 | [□ 이름 ……… 종류] 행(고른 행 = ac 테두리 · sel) |
| S22-03 | 서버 준비 중 카드 | 권한(UNMASK → 역할 · 권한) · 라이브 해제 스위치 · 최근 해제(GET /audit?action=unmask) |
| S22-04 프리셋 | 체크박스 세로 목록 | 고를 수 있는 칩(켜짐 = acb · ac · act), 두 개씩 줄 바꿈 |
| 영상 위 마스크 이름 | 긴 이름이 잘림 | 짧은 이름("마스크 1") — 긴 설명은 목록에 |

### 2차(10-26, 재부팅 뒤 이어서)

| 구역 | 1차 | 2차 |
|---|---|---|
| 카드 머리 `?` | 줄 오른쪽 끝 | 와이어프레임 `.ch` 처럼 제목(· ● 변경됨) 바로 뒤(`cardHead` · S22 `sectionHead`) |
| 세그먼트 묶음 | 단추를 늘어놓기만 | `.seg` 틀(bg 바탕 · ln2 테두리 · 2px 안쪽, 고른 것 acb · act · 600) — 전송 · 빠른 선택 · 모드 · 붓 · S22 도구 |
| 경로의 카메라 칸 | 테두리 있는 콤보 | 굵은 글자처럼 보이는 평평한 칸(S22 는 흐린 글자 + `›` + "PTZ · 마스킹") — 누르면 카메라 목록 |
| 녹음 잠김 칩 | 글자만 | 자물쇠 아이콘 + "잠김"(`glyphChipLabel`), 해제되면 아이콘 없이 "▲ 녹음 · 청취 허용" / "▲ 청취만 허용" |
| PTZ 팬 · 틸트 | 화살표 있는 숫자 칸 + ° | 화살표 없는 64px 칸("-60" · "+75"), ° 는 칸 밖 |
| 허용 프리셋 칩 | 격자 — 둘째 칩이 첫 칸 너비만큼 밀림 · 공용 단추 높이 | 줄마다 왼쪽부터 두 개씩(flex-wrap) · 높이 kBadge |
| 서버 전환 중 | S10 저장만 잠김 · S22 없음 | S10 · S22 모두 칸 · 스위치 · 캔버스 · 카메라 고르기 잠김 + "서버 전환 중 · 변경 잠김" 툴팁, 상태 칩 "● 저장 잠김 · 서버 전환 중"; 그동안 누른 저장은 "● 저장 대기 · 전환 뒤 보냄" → 전환이 끝나면 한 번 보냄(공통 규칙) |
| 메뉴 · 링크 | 등록 안 된 화면으로도 의도를 보냄 | `can_open`(설정 페이지 id · 의도 등록 여부)으로 판정 — 없으면 비활성 + "화면 준비 중 — 설정 페이지 '<id>' 이 아직 없습니다" (설정 메뉴 · 업로드 대기 링크 · UNMASK 역할 링크) |

## 요소 대조 — S10

| ID | 와이어프레임 | 구현(objectName) | 상태 |
|---|---|---|---|
| S10-01 | 경로 · `?` · 저장 상태 칩 · [되돌리기] [저장] · 설정 메뉴 · 저장 실패 띠 | `S10-path` · `S10-camera` · `S10-status`(saveState) · `S10-revert` · `S10-save` · `S10-nav-*` · `S10-failed`(+`S10-retry` · `S10-discard`) | 같음 |
| S10-01 보안 | 계정 · 비밀번호 · 인증 방식 · Basic 허용 스위치 · ▲ 경고 | `S10-sec` · `S10-sec-user` · `S10-sec-password` · `S10-sec-auth` · `S10-sec-basic` · `S10-sec-basic-label` · `S10-sec-warn` | 같음 |
| 머리 | 이름 · ID · 모델 · 주소 · REC · [장치 교체] | `S10-head-name` · `S10-head-meta` · `S10-head-rec` · `S10-10` | REC 글은 "● REC · 녹화 채널 수신 중"(진단 API 의 상태) — 와이어프레임 "세그먼트 3초 전 닫힘" 은 진단에 마지막 세그먼트 시각이 생기면 |
| S10-02 | 녹화 · 라이브 채널 고르기 | `S10-02-record` · `S10-02-live` | 같음 |
| S10-03 | 사다리 표 + 큰 타일 스위치 · 빠른 시작 · 전송 TCP/UDP/멀티캐스트 | `S10-03` · `S10-03-ladder` · `S10-03-fast` · `S10-03-tcp` · `-udp` · `-multicast` | 멀티캐스트 비활성(계약 `rtsp_transport` 은 tcp · udp) |
| S10-04 | 모드 4 · 붓 3 · 7×24 칸 · 범례 · "스케줄 모드에서만 적용" · Asia/Seoul | `S10-04-continuous/schedule/event/off` · `S10-04-brush-c/e/n` · `S10-04-grid` · `S10-04-note` · `S10-04-tz` | 같음 |
| S10-05 | − 값 + · 실제 · 하루 · 인덱스 · 빠른 선택 7 · 같은 그룹 · [그룹에 적용…] / ● n대에 적용 예정 [취소] | `S10-05-down/value/up` · `S10-05-actual/perday/index` · `S10-05-p1…p60` · `S10-05-groupname` · `S10-05-group` · `S10-05-group-pending` · `S10-05-group-cancel` | 같음 |
| S10-06 | 사전 · 사후 · 보존 · 녹음 잠김 · ? · [해제 요청…] | `S10-06-pre/post/retention` · `S10-06-audio-lock`(자물쇠 + 잠김) · `S10-06-audio` · 대화 상자 `S10-06-dialog` | 보존 일수는 숫자 칸(운영 방침 상한 API 없음) |
| S10-07 | 암호 스위트 · 이중 녹화 스위치 · 라벨 | `S10-07-cipher` · `S10-07-dual` · `S10-07-dual-label` | 라벨 "대기 노드도 녹화"(노드 이름은 이중화 API 에서) |
| S10-08 | 이벤트 영상 고르기 · ▲ 업로드 대기 | `S10-08-target` · `S10-08-pending` | 같음 |
| S10-09 | 노드당 · 합계 | `S10-09-node` · `S10-09-total` | 같음 |
| S10-10 | 장치 교체 대화 상자(2단계) | `S10-10-dialog` · `S10-10-host/user/password` · `S10-10-start` · `S10-10-cancel` · `S10-10-result` | 같음(서버 엔드포인트 없으면 대화 상자 안 서버 준비 중) |

## 요소 대조 — S22

| ID | 와이어프레임 | 구현(objectName) | 상태 |
|---|---|---|---|
| 머리 | 설정 › 카메라 › 카메라 › PTZ · 마스킹 · ? · 상태 · [되돌리기] [저장] | `S22-head` · `S22-camera` · `S22-status` · `S22-revert` · `S22-save` | 같음(카메라는 고를 수 있는 칸) |
| S22-06 | ▲ 해상도 바뀜 띠 + [위치 확인 완료] | `S22-06` · `S22-06-text` · `S22-06-confirm` | 같음 |
| S22-01 | 마스크 영역 ? · 도구 3 · 휴지통 · 영상 판 · 마스크 상자 · 해상도 표시 | `S22-01` · `S22-01-select/rect/poly` · `S22-01-delete` · `S22-01-stage` · `S22-01-canvas` · `S22-01-resolution` | "프리셋 1 정문 전경" 표시 없음(지금 PTZ 위치 API 없음) · "그리는 중" 은 실제 그릴 때만 |
| S22-01 목록 | 마스크 n · 행 [□ 이름 · 종류] · 빈 상태 | `S22-01-count` · `S22-01-list` · `S22-01-empty` | 같음 |
| S22-02 | 라이브 · 재생 · 내보내기 스위치 · ▲ 재인코딩 칩 · [원본 녹화에 입히기…] / ● 원본에 입힘 [취소] | `S22-02-live/playback/export` · `S22-02-export-warn` · `S22-02-burn` · `S22-02-burn-on` · `S22-02-burn-cancel` | 원본 단추는 둘째 줄(좁은 폭) |
| S22-03 | 권한 UNMASK · n명 · 라이브 해제 스위치 · 최근 | `S22-03-roles` · `S22-03-live` · `S22-03-live-label` · `S22-03-recent` | "n명" 대신 "역할 · 권한" 링크(보유자 수 API 없음) |
| S22-04 | 팬 · 틸트 · 홈 복귀 · 허용 프리셋 칩 · 조작 기록 | `S22-04-pan-min/max` · `S22-04-tilt-min/max` · `S22-04-home` · `S22-04-preset-<token>` · `S22-04-state` | 홈 복귀 글에 "· 프리셋 1" 없음(홈 프리셋 필드 없음) |
| S22-04 칩 | 허용 프리셋 칩 줄 바꿈 | 두 개씩 왼쪽부터(flex-wrap) | 같음 |
| S22-05 | 녹음 · 잠김 · ? · [카메라 설정] | `S22-05` · `S22-05-lock`(자물쇠 + 잠김, 카메라 audio_policy) · `S22-05-settings` | 같음 |

## 핸들러 대조 — CameraSettings.dc.html(onClick 33)

| # | DCLogic 핸들러(요소) | 상태 전환 | 구현 | 시험 |
|---|---|---|---|---|
| 1 | `revert`(도구줄 되돌리기) | 모든 초안 = 기준, save idle | ✓ `S10-revert` → `revert()` | Handlers.S10ChannelSwitchesTransportAndSegmentSteps |
| 2 | `save` | 변경 0 이면 무시 · 실패면 failed 띠 · 성공이면 기준 갱신 | ✓ `S10-save` → PUT 한 번(와이어프레임의 failNext 는 실제 서버 실패로) | Handlers.S10ToggleBasicWarnsAndSaves · CameraSettingsTest.EditMarksDirtyAndSaveSendsOnePatch |
| 3 | `retry`(실패 띠 다시 시도) | 저장 다시 | ✓ `S10-retry` | CameraSettingsTest.SaveFailureKeepsChangesUntilRetry |
| 4 | `revert`(실패 띠 버리기) | 되돌리기 | ✓ `S10-discard` | 같은 시험 |
| 5 | `n.pick`(카메라 메뉴 7) | 스트림 · 녹화 ↔ 보안 · 계정 묶음 전환, 그 밖은 링크 | ✓ `S10-nav-*` — 일반 · 장치도 이 페이지 묶음, PTZ · 마스킹 = privacyRequested(이 카메라), 진단 = camera.diagnose, 이벤트 = settings.open event_rules, 영상 = 비활성(서버 준비 중) | Handlers.S10NavPickSwitchesSectionOrOpensScreen |
| 6 | `n.pick`(시스템 메뉴 4) | 다른 화면 | ✓ settings.open storage · cluster · roles · shortcuts | 같은 시험 |
| 7 | `openReplace` | dlg = replace | ✓ `S10-10` → `askReplace()` | Handlers.S10ReplaceDialogCancel |
| 8 | `toggleBasic` | basic 반전 · 변경됨 · ▲ 경고 · 인증 방식 | ✓ `S10-sec-basic`(서버가 `allow_basic_auth` 를 돌려줄 때) | Handlers.S10ToggleBasicWarnsAndSaves · S10SwitchesLockWhenServerLacksField |
| 9 | `toggleLadder` | ladder 반전 | ✓ `S10-03-ladder` → `ladder_large_record` | Handlers.S10ChannelSwitchesTransportAndSegmentSteps |
| 10 | `toggleFast` | fast 반전 | ✓ `S10-03-fast` → `fast_start` | 같은 시험 |
| 11 | `t.pick`(TCP · UDP · 멀티캐스트) | transport | ✓ TCP · UDP / △ 멀티캐스트 비활성 + 툴팁(계약 밖) | 같은 시험 |
| 12 | `segDown` | max(1, seg−1) | ✓ `S10-05-down` | 같은 시험(1 에서 멈춤) |
| 13 | `segUp` | min(60, seg+1) | ✓ `S10-05-up` | 같은 시험(60 에서 멈춤) |
| 14 | `p.pick`(빠른 선택 7) | seg = v | ✓ `S10-05-p<v>` | CameraSettingsTest.SaveFailureKeepsChangesUntilRetry |
| 15 | `openGroup` | dlg = group | ✓ `S10-05-group` | Handlers.S10GroupDialogCancelConfirmAndCancelPending |
| 16 | `cancelGroup` | group = false | ✓ `S10-05-group-cancel` | 같은 시험 |
| 17 | `m.pick`(모드 4) | 끄기 = dlg off, 그 밖 = mode | ✓ `S10-04-<mode>` | Handlers.S10ModesBrushesAndOffDialogCancel |
| 18 | `br.pick`(붓 3) | brush | ✓ `S10-04-brush-*` | 같은 시험 · CameraSettingsTest.SchedulePaintsOnlyInScheduleMode |
| 19 | `c.paint`(7×24 칸) | 스케줄 모드에서만 칠함 | ✓ `S10-04-grid`(끌어 칠하기 포함) | 같은 시험 |
| 20 | `openAudio` | dlg = audio | ✓ `S10-06-audio` → `askAudioUnlock()` | Handlers.S10AudioUnlockRequestSendsBasis |
| 21 | `toggleDual` | dual 반전 · 라벨 · 합계 ×2 | ✓ `S10-07-dual` | Handlers.S10ToggleDualChangesLabel |
| 22 | `closeDlg`(녹화 끄기 ✕) | dlg = null | ✓ DangerConfirm 창 닫기 · Esc | (대화 상자 공용 동작) |
| 23 | `closeDlg`(녹화 끄기 취소) | dlg = null · 모드 그대로 | ✓ `dangerCancel` | Handlers.S10ModesBrushesAndOffDialogCancel |
| 24 | `confirmOff` | mode = off(저장 때 반영) | ✓ 사유 + 카메라 이름 일치 뒤 `dangerExecute` | CameraSettingsTest.RecordingOffNeedsDangerConfirm |
| 25 | `closeDlg`(그룹 ✕) | dlg = null | ✓ 창 닫기 | — |
| 26 | `closeDlg`(그룹 취소) | dlg = null | ✓ `S10-05-dialog-cancel` | Handlers.S10GroupDialogCancelConfirmAndCancelPending |
| 27 | `confirmGroup` | group = true | ✓ `S10-05-dialog-apply` | 같은 시험 · CameraSettingsTest.GroupApplySendsSegmentToOtherMembersOnSave |
| 28 | `closeDlg`(녹음 ✕) | dlg = null | ✓ 창 닫기 | — |
| 29 | `closeDlg`(녹음 취소) | dlg = null | ✓ `S10-06-cancel`(아무것도 보내지 않음) | Handlers.S10AudioUnlockRequestSendsBasis |
| 30 | `closeDlg`(요청 보내기) | dlg = null | ✓ `S10-06-send` — 실제로 PUT `{site_type, audio_policy, audio_basis, current_password}` 을 보내고 성공이면 닫힘 · 실패는 대화 상자 안에 | 같은 시험 |
| 31 | `closeDlg`(장치 교체 ✕) | dlg = null | ✓ 창 닫기 | — |
| 32 | `closeDlg`(장치 교체 취소) | dlg = null | ✓ `S10-10-cancel` | Handlers.S10ReplaceDialogCancel |
| 33 | `closeDlg`(조사 시작) | dlg = null | ✓ `S10-10-start` — POST /cameras/{id}/replace, 성공이면 닫고 다시 불러옴 · 404 면 서버 준비 중 | CameraSettingsTest.ReplaceShowsServerPendingFromRealCall |
| — | `setTheme`(AppBar) | 테마 | 공용(AppBar) | — |

## 핸들러 대조 — Privacy.dc.html(onClick 14)

| # | DCLogic 핸들러 | 상태 전환 | 구현 | 시험 |
|---|---|---|---|---|
| 1 | `revert` | 초안 = 기준 | ✓ `S22-revert` | Handlers.S22ToolsSelectDeleteAndRevert |
| 2 | `save` | 기준 = 초안 | ✓ `S22-save` → PUT {privacy_masks, ptz_limits} | Handlers.S22LiveUnmaskAndResolutionConfirmSave |
| 3 | `confirmRes` | resChanged = false · 표시 "· 확인됨" | ✓ `S22-06-confirm` — 초안의 resolution_review 를 비움(저장 때 반영 · 감사) | 같은 시험 |
| 4 | `t.pick`(도구 3) | tool | ✓ `S22-01-select/rect/poly` (+ V · R · P) | Handlers.S22ToolsSelectDeleteAndRevert |
| 5 | `delMask` | 고른 마스크 지움 · 다음 것 고름 | ✓ `S22-01-delete`(+ Del) | 같은 시험 |
| 6 | `m.pick`(영상 위 마스크) | sel | ✓ `S22-01-canvas` 선택 도구로 누름 | 같은 시험 |
| 7 | `sc.toggle`(범위 3) | live · play · exp 반전 · 내보내기 경고 | ✓ `S22-02-live/playback/export` | Handlers.S22ScopeSwitches |
| 8 | `openBurn` | dlg = burn | ✓ `S22-02-burn` → DangerConfirm | Handlers.S22BurnInDialogFlow |
| 9 | `cancelBurn` | burn = false | ✓ `S22-02-burn-cancel` | 같은 시험 |
| 10 | `r.pick`(목록 행) | sel | ✓ `S22-01-list` | Handlers.S22ToolsSelectDeleteAndRevert |
| 11 | `toggleLiveUnmask` | liveUnmask 반전 · "허용"/"허용 안 함" | ✓ `S22-03-live` → privacy_masks.live_unmask | Handlers.S22LiveUnmaskAndResolutionConfirmSave |
| 12 | `closeDlg`(원본 ✕) | dlg = null | ✓ 창 닫기 · Esc | — |
| 13 | `closeDlg`(원본 취소) | dlg = null | ✓ `dangerCancel` | Handlers.S22BurnInDialogFlow |
| 14 | `confirmBurn` | burn = true | ✓ 사유 + 이름 일치 뒤 실행 | 같은 시험 · CameraSettingsTest.PrivacyBurnInConfirmAndSaveWhenServerSupportsIt |
| — | (와이어프레임 링크) 설정 메뉴 · [카메라 설정] | 다른 화면 | ✓ `S22-nav-*` — 카메라 묶음은 cameraSettingsRequested(같은 카메라 · 묶음), 시스템은 settings.open | Handlers.S22NavAndPresetChips |
| — | (칩) 허용 프리셋 | — | ✓ `S22-04-preset-<token>` 켜고 끄기 | 같은 시험 |

## 화면 상태 6종

| 상태 | S10 | S22 |
|---|---|---|
| 불러오는 중 | `S10-state` loading(회색 자리표시) | `S22-state` loading |
| 빈 상태 | 카메라 0대 → "등록된 카메라가 없습니다" + [카메라 추가](camera.add) | 같음 |
| 오류 | 원인 + 다시 시도(목록 · 상세) | 같음 |
| 권한 없음 | 403 → no_permission(camera.manage) · 권한이 없으면 읽기 전용(모든 칸 · 스위치 비활성 + "권한: camera.manage 필요" 툴팁, 상태 칩 "읽기 전용") | 같음(캔버스 읽기 전용) |
| 서버 전환 중 | 칸 · 스위치 · 카메라 고르기 잠김 + 툴팁 "서버 전환 중 · 변경 잠김", 상태 칩 "● 저장 잠김 · 서버 전환 중"; 저장을 누르면 "● 저장 대기 · 전환 뒤 보냄" → 전환 끝나면 한 번 보냄 (Handlers.S10ServerSwitchingLocksAndResendsSave) | 같음 + 캔버스 읽기 전용 · 프리셋 칩 잠김 (Handlers.S22ServerSwitchingQueuesSave) |
| 저장 실패 | ✕ 저장 실패 띠 · 변경 n개 유지 + [다시 시도] [버리기] | 같음 |
| (서버 준비 중) | 계약 필드가 응답에 없으면 해당 스위치 · 단추 비활성 + 툴팁, 영상 메뉴 비활성 | privacy_masks · ptz_limits 가 없으면 ▲ 서버 준비 중 띠 · 저장 잠김 |
| (화면 준비 중) | 등록되지 않은 설정 페이지 · 의도로 가는 메뉴 · 업로드 대기 링크 비활성 + 툴팁 (Handlers.S10NavLinksDisabledWhenScreenMissing) | 메뉴 · UNMASK 역할 링크 같음 (Handlers.S22LinksDisabledWhenScreenMissingAndAudioLockGlyph) |

## 위험 동작

| 동작 | 확인 | 감사 |
|---|---|---|
| 녹화 끄기(S10-04) | DangerConfirm: "○ 끄는 동안 녹화 공백" · 사유 · 카메라 이름 입력 → 저장 때 반영 | 저장 본문 `reason` |
| 그룹에 적용(S10-05) | 대상 목록(현재 값 → 새 값) 확인 → 저장 때 반영 | 서버 |
| 녹음 해제 요청(S10-06) | 근거 · 사유 · 비밀번호 재확인 | 서버(audio.policy) |
| 원본 녹화에 입히기(S22-02) | DangerConfirm: "✕ 되돌릴 수 없음" · 사유 · 카메라 이름 → 저장 때 반영 | 저장 본문 `reason` |
| Basic 허용(S10-01) | 확인 대신 ▲ 경고 띠(와이어프레임과 같음) · 저장 때 감사 | 서버 |

## 계약 요청(서버 · PRD)

이 화면은 아래 필드를 계약 모양으로 보내고 받는다. 서버가 아직 돌려주지 않으면 비활성(서버 준비 중)이다.

| 필드 · 엔드포인트 | 출처 | 비고 |
|---|---|---|
| 카메라 `allow_basic_auth` | PRD R5.3 · R15 | 응답에 있어야 스위치가 켜진다 |
| 카메라 `fast_start` · `ladder_large_record` | **PRD 에 없음** — 와이어프레임 S10-03 스위치 | 이름은 이 화면이 정함. PRD R3.4-1 · R20 에 카메라별 설정 열로 넣어 달라 |
| 카메라 `site_type` · `audio_policy` · `audio_basis` | PRD R8.10 | 해제 요청의 재인증 비밀번호는 카메라 `password` 와 겹쳐 `current_password` 로 보낸다 — PRD "재인증" 규칙과 맞춰 달라. "시스템관리자 승인" 흐름(요청 → 승인)은 PRD 에 없다 |
| GET `/storage/event-targets` 의 항목 모양 | PRD 표(모양 없음) | `[{id, kind: remote/local/none, name, address?, pending?, state?}]` 로 읽는다 |
| `privacy_masks.live_unmask` · `privacy_masks.resolution_review{from,to}` | **PRD 에 없음** — S22-03 · S22-06 | 서버가 해상도 변경을 감지해 채우고, 확인은 null 로 저장 |
| GET `/audit?action=unmask&target=&limit=1` | PRD `GET /audit` | 최근 해제 표시(audit.view 가 없으면 권한 글) |
| UNMASK 보유자 수 | 없음 | "UNMASK · n명" 대신 역할 · 권한 링크 |
| `rtsp_transport: multicast` | PRD 는 tcp · udp | 멀티캐스트 단추는 비활성 |

## 공용 변경 요청

- **설정 작업 공간 왼쪽 목록(MainWindow `settings_nav_`)** 과 이 화면의 설정 메뉴(CameraNav)가 나란히 둘 보인다. 와이어프레임은 설정 메뉴 하나(카메라 7 · 시스템 4)뿐이다 — 카메라 묶음 페이지(camera · privacy)를 열 때 공용 목록을 숨기거나, 공용 목록이 카메라 하위 묶음을 품도록 바꿔 달라. 지금은 본문이 공용 목록 너비(약 150px)만큼 좁다.
- **공용 아이콘(res/icons)** 에 trash · lock · arrows-left-right(Phosphor)가 없어 이 폴더에서 선으로 그린다(`glyphIcon` · 칩은 `glyphChipLabel`). 공용 세트에 넣어 주면 바꾼다.
- **ui::kit 세그먼트 틀 · 아이콘 칩** — `.seg` 틀(`segFrame`)과 아이콘 칩(`glyphChipLabel`)을 이 폴더에 두었다. 다른 화면도 같은 모양이면 kit 으로 옮기기를 제안.
- **설정 페이지 · 의도 등록 여부** 는 `MainWindow::settingsPageIds()` · `ScreenHost::hasIntent()` 로 판정한다(install.cpp, 공용 파일은 고치지 않음). 페이지가 나중에 등록돼도 보일 때마다 다시 판정한다.
- **ui::kit 스위치** 가 없어 이 폴더에 `SwitchButton` 을 두었다(다른 화면 S8-06 · S12 등도 같은 모양을 쓴다) — kit 으로 옮기기를 제안.
- **Toolbar `?` 자리**: kit 은 `?` 를 도구줄 오른쪽 끝에 두지만 와이어프레임은 화면 이름 바로 뒤다. 이 화면은 와이어프레임대로 이름 뒤에 둔다.
- 설정 페이지 id `event_rules` · `storage` · `cluster` · `shortcuts` 는 아직 등록되지 않았다 — 등록되면 메뉴가 그 페이지로 간다(지금은 설정 작업 공간만 연다).

## 남은 차이

- 공용 설정 목록이 왼쪽에 하나 더 있어 본문이 좁다(위 공용 요청).
- REC 글: "세그먼트 3초 전 닫힘" 대신 "녹화 채널 수신 중"(진단 API 에 마지막 세그먼트 시각 없음).
- 보존 일수: "30일 · 운영 방침" 고르기 대신 숫자 칸(운영 방침 상한 API 없음).
- 이중 녹화 라벨의 노드 이름(NODE-B) 대신 "대기 노드".
- S22 영상 판: 라이브 영상이 없으면 "영상 없음", 지금 프리셋 이름 표시 없음 · 홈 복귀 글에 홈 프리셋 없음.
- S22-03 "UNMASK · n명" 대신 링크.
- S22 적용 범위의 [원본 녹화에 입히기…] 가 둘째 줄(본문 폭).
- 멀티캐스트 전송 비활성(계약 밖).
- S22 마스크 목록 아래 빈 자리가 와이어프레임보다 크다(오른쪽 열이 영상 판 높이를 따라 늘어남).
- 비밀번호 칸은 "바꿀 때만 입력"(서버가 비밀번호를 돌려주지 않음) — 와이어프레임은 ●●● 로 채워 보임.
- 대조 grab 에서는 시스템 메뉴(저장소 · 이중화 · 역할 · 단축키) · UNMASK 링크가 흐리다 — 시험 창에 그 설정 페이지가 등록되지 않아서(화면 준비 중 판정, 실제 앱은 등록된 만큼 켜짐).

비교 이미지(2차): `build/check/fidelity/cmp-s10-v2.png` · `cmp-s10-sec-v2.png` · `cmp-s22-v2.png`.

## 헤디드 E2E 시나리오(돌리지 않음)

- `apps/nvr-client/e2e/scenarios/s10-camera-settings.json` — 설정 메뉴 · 경로 · 세그먼트 · 녹화 끄기 확인 · 저장 · 보안 · 계정 묶음 · 메뉴로 PTZ · 마스킹
- `apps/nvr-client/e2e/scenarios/s22-privacy.json` — 서버 준비 중 판정 · S22-06 · 라이브 해제 · 그리기 · 원본 입히기 확인 · 메뉴로 카메라 설정
- `apps/nvr-client/e2e/scenarios/sb10-camera-replace.json` — SB10 카메라 교체: 장치 교체 대화 상자 → 조사 시작(2단계) → 마스크 재확인(S22-06) → 카메라 설정 복귀
