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

### 3차(10-26, 독립 검토 차이 16건)

| 구역 | 2차 | 3차 |
|---|---|---|
| 공용 설정 목록 중복 | 공용 `settingsNav` 옆에 CameraNav 가 또 있어 본문이 약 150px 좁음(S22 영상 판 360px · 적용 범위 단추 둘째 줄) | camera · privacy 페이지가 열려 있는 동안 공용 목록을 숨김(install.cpp 가 `settingsPageOpened` 를 받아 판정 — 공용 파일은 고치지 않음). 다른 설정 페이지를 열면 다시 보임 |
| 머리 REC 글 | "● REC · 녹화 채널 수신 중" | "● REC · 세그먼트 n초 전 닫힘"(진단 `channels.record.last_segment_us`, 1초마다 다시 씀 · 보이는 동안 5초마다 진단 다시 받음). 시각이 없으면 예전 글 |
| REC 글 전환 시점 | 기준(base) 모드 — 저장 뒤에만 "○ 녹화 꺼짐" | 와이어프레임 recLabel 처럼 초안 모드 — confirmOff 즉시 "○ 녹화 꺼짐", 되돌리면 REC |
| S10-06 보존 일수 | 숫자 칸(spin) | 고르기 — 운영 방침 값은 "30일 · 운영 방침", 방침보다 긴 값은 목록에 없음(카메라 `retention_policy_days`) |
| S10-07 이중 녹화 라벨 | "대기 노드도 녹화 · 세션 +1" | "NODE-B 도 녹화 · 세션 +1" — 로그인 응답 클러스터 노드 중 지금 노드가 아닌 것(standby 먼저). 세션 · 노드 정보가 없으면 예전 글 |
| S10-03 멀티캐스트 | 비활성 + 툴팁 | t.pick('mc') — `rtsp_transport: "multicast"` 로 고름 · 저장(서버가 거부하면 실패 띠) |
| S10-01 비밀번호 | 빈 칸 + "바꿀 때만 입력" | 저장된 비밀번호는 ●●●(10자 자리 표시). 누르면 비우고, 비운 채 나가면 다시 ●●● — 자리 표시는 초안에 안 들어감 |
| S10-05 통계 | 카드 높이에 걸쳐 띄엄띄엄 · 라벨-값 멀리 | −/값/+ 오른쪽 촘촘한 3줄 격자(gap 2 · 10px, 내용 크기 고정), 남는 높이는 카드 아래로 |
| S22 영상 판 | "영상 없음" · 해상도만 | 라이브 영상(대조 grab 은 sample_video 가짜 라이브 소스) + "1920×1080 · 프리셋 1 정문 전경"(`privacy_masks.preset`) · 사각형을 끄는 동안 점선 상자 안 "그리는 중" |
| S22-04 홈 복귀 | "2분 뒤" | "2분 뒤 · 프리셋 1"(`ptz_limits.home_preset`) · "5분 뒤 · 프리셋 1" · "안 함" |
| S22-04 조작 기록 | "✓ 켜짐 · 늘 기록" | "✓ 켜짐"("늘 기록" 은 툴팁) |
| S22-03 권한 | "UNMASK · 역할 · 권한" | "UNMASK · 2명" — GET /users → 사용자마다 GET /users/{id}/effective?camera= 의 `effective_perms` 에 UNMASK(256) 비트(비활성 계정 제외). 못 보면(403 등) 예전 링크 글 |
| S22-02 원본 녹화에 입히기 | 둘째 줄 | 스위치 줄 오른쪽 끝 |
| S22 마스크 목록 | 목록 높이 최대 5줄(빈 자리 140px+) | 행 수만큼(5줄 넘으면 스크롤) — 아래 빈 자리 없음 |
| S22 경로 카메라 칸 | 가장 긴 카메라 이름만큼 넓어 "› PTZ · 마스킹" 앞에 틈 | 고른 이름 폭에 맞춤(`fitFlatCombo`, 펼친 목록은 가장 긴 이름만큼) — S10 경로도 같음 |
| S22 저장 단추(저장됨) | 회색 비활성 | 와이어프레임처럼 기본(파란) 모양 — 바꾼 것이 없으면 눌러도 보내지 않음(save 가 무시). 서버 준비 중 · 읽기 전용 · 저장 중에는 그대로 비활성 |
| S22-04 틸트 값 순서 | 정리 안 됨 | **와이어프레임 값 오류로 판정**: 입력 칸 aria "틸트 최소" = -5 · "틸트 최대" = -60 은 최소 > 최대라 계약 `tilt:[최소, 최대]` 로 저장할 수 없다. 같은 범위를 클라이언트는 팬과 같은 "최소 ~ 최대" 순서 "-60 ~ -5" 로 보인다(대조 데이터 `{-60, -5}` 유지). 캔버스를 "-60 ~ -5" 로 고치기를 디자인에 요청 |

## 요소 대조 — S10

| ID | 와이어프레임 | 구현(objectName) | 상태 |
|---|---|---|---|
| S10-01 | 경로 · `?` · 저장 상태 칩 · [되돌리기] [저장] · 설정 메뉴 · 저장 실패 띠 | `S10-path` · `S10-camera` · `S10-status`(saveState) · `S10-revert` · `S10-save` · `S10-nav-*` · `S10-failed`(+`S10-retry` · `S10-discard`) | 같음 |
| S10-01 보안 | 계정 · 비밀번호(●●●) · 인증 방식 · Basic 허용 스위치 · ▲ 경고 | `S10-sec` · `S10-sec-user` · `S10-sec-password` · `S10-sec-auth` · `S10-sec-basic` · `S10-sec-basic-label` · `S10-sec-warn` | 같음(비밀번호는 ●●● 자리 표시) |
| 머리 | 이름 · ID · 모델 · 주소 · REC · [장치 교체] | `S10-head-name` · `S10-head-meta` · `S10-head-rec` · `S10-10` | 같음 — "● REC · 세그먼트 3초 전 닫힘"(진단 last_segment_us) · 끄기 확인 즉시 "○ 녹화 꺼짐" |
| S10-02 | 녹화 · 라이브 채널 고르기 | `S10-02-record` · `S10-02-live` | 같음 |
| S10-03 | 사다리 표 + 큰 타일 스위치 · 빠른 시작 · 전송 TCP/UDP/멀티캐스트 | `S10-03` · `S10-03-ladder` · `S10-03-fast` · `S10-03-tcp` · `-udp` · `-multicast` | 같음(멀티캐스트 = `rtsp_transport: "multicast"`) |
| S10-04 | 모드 4 · 붓 3 · 7×24 칸 · 범례 · "스케줄 모드에서만 적용" · Asia/Seoul | `S10-04-continuous/schedule/event/off` · `S10-04-brush-c/e/n` · `S10-04-grid` · `S10-04-note` · `S10-04-tz` | 같음 |
| S10-05 | − 값 + · 실제 · 하루 · 인덱스 · 빠른 선택 7 · 같은 그룹 · [그룹에 적용…] / ● n대에 적용 예정 [취소] | `S10-05-down/value/up` · `S10-05-stats`(`-actual/perday/index`) · `S10-05-p1…p60` · `S10-05-groupname` · `S10-05-group` · `S10-05-group-pending` · `S10-05-group-cancel` | 같음 |
| S10-06 | 사전 · 사후 · 보존 · 녹음 잠김 · ? · [해제 요청…] | `S10-06-pre/post/retention`(고르기 · "30일 · 운영 방침") · `S10-06-audio-lock`(자물쇠 + 잠김) · `S10-06-audio` · 대화 상자 `S10-06-dialog` | 같음 |
| S10-07 | 암호 스위트 · 이중 녹화 스위치 · 라벨 | `S10-07-cipher` · `S10-07-dual` · `S10-07-dual-label` | 같음("NODE-B 도 녹화 · 세션 +1", 노드 이름 = 세션 클러스터 노드) |
| S10-08 | 이벤트 영상 고르기 · ▲ 업로드 대기 | `S10-08-target` · `S10-08-pending` | 같음 |
| S10-09 | 노드당 · 합계 | `S10-09-node` · `S10-09-total` | 같음 |
| S10-10 | 장치 교체 대화 상자(2단계) | `S10-10-dialog` · `S10-10-host/user/password` · `S10-10-start` · `S10-10-cancel` · `S10-10-result` | 같음(서버 엔드포인트 없으면 대화 상자 안 서버 준비 중) |

## 요소 대조 — S22

| ID | 와이어프레임 | 구현(objectName) | 상태 |
|---|---|---|---|
| 머리 | 설정 › 카메라 › 카메라 › PTZ · 마스킹 · ? · 상태 · [되돌리기] [저장] | `S22-head` · `S22-camera` · `S22-status` · `S22-revert` · `S22-save` | 같음(카메라는 고를 수 있는 칸) |
| S22-06 | ▲ 해상도 바뀜 띠 + [위치 확인 완료] | `S22-06` · `S22-06-text` · `S22-06-confirm` | 같음 |
| S22-01 | 마스크 영역 ? · 도구 3 · 휴지통 · 영상 판 · 마스크 상자 · 해상도 표시 | `S22-01` · `S22-01-select/rect/poly` · `S22-01-delete` · `S22-01-stage` · `S22-01-video` · `S22-01-canvas` · `S22-01-resolution` | 같음("· 프리셋 1 정문 전경" = privacy_masks.preset, "그리는 중" 은 끄는 동안 — 와이어프레임도 그리는 중의 한 장면) |
| S22-01 목록 | 마스크 n · 행 [□ 이름 · 종류] · 빈 상태 | `S22-01-count` · `S22-01-list` · `S22-01-empty` | 같음 |
| S22-02 | 라이브 · 재생 · 내보내기 스위치 · ▲ 재인코딩 칩 · [원본 녹화에 입히기…] / ● 원본에 입힘 [취소] | `S22-02-live/playback/export` · `S22-02-export-warn` · `S22-02-burn` · `S22-02-burn-on` · `S22-02-burn-cancel` | 같음(원본 단추는 스위치 줄 오른쪽 끝) |
| S22-03 | 권한 UNMASK · n명 · 라이브 해제 스위치 · 최근 | `S22-03-roles`("UNMASK · 2명") · `S22-03-live` · `S22-03-live-label` · `S22-03-recent` | 같음(사용자 목록을 못 보면 "UNMASK · 역할 · 권한") |
| S22-04 | 팬 · 틸트 · 홈 복귀 · 허용 프리셋 칩 · 조작 기록 | `S22-04-pan-min/max` · `S22-04-tilt-min/max` · `S22-04-home`("2분 뒤 · 프리셋 1") · `S22-04-preset-<token>` · `S22-04-audit`("✓ 켜짐") · `S22-04-state` | 같음 — 틸트 순서는 3차 표 "틸트 값 순서"(와이어프레임 값 오류) |
| S22-04 칩 | 허용 프리셋 칩 줄 바꿈 | 두 개씩 왼쪽부터(flex-wrap) | 같음 |
| S22-05 | 녹음 · 잠김 · ? · [카메라 설정] | `S22-05` · `S22-05-lock`(자물쇠 + 잠김, 카메라 audio_policy) · `S22-05-settings` | 같음 |

## 핸들러 대조 — CameraSettings.dc.html(onClick 33)

| # | DCLogic 핸들러(요소) | 상태 전환 | 구현 | 시험 |
|---|---|---|---|---|
| 1 | `revert`(도구줄 되돌리기) | 모든 초안 = 기준, save idle | ✓ `S10-revert` → `revert()` | Handlers.S10ChannelSwitchesTransportAndSegmentSteps · S10ConfirmOffSwitchesRecLabelBeforeSave |
| 2 | `save` | 변경 0 이면 무시 · 실패면 failed 띠 · 성공이면 기준 갱신 | ✓ `S10-save` → PUT 한 번(와이어프레임의 failNext 는 실제 서버 실패로) | Handlers.S10ToggleBasicWarnsAndSaves · CameraSettingsTest.EditMarksDirtyAndSaveSendsOnePatch |
| 3 | `retry`(실패 띠 다시 시도) | 저장 다시 | ✓ `S10-retry` | CameraSettingsTest.SaveFailureKeepsChangesUntilRetry |
| 4 | `revert`(실패 띠 버리기) | 되돌리기 | ✓ `S10-discard` | 같은 시험 |
| 5 | `n.pick`(카메라 메뉴 7) | 스트림 · 녹화 ↔ 보안 · 계정 묶음 전환, 그 밖은 링크 | ✓ `S10-nav-*` — 일반 · 장치도 이 페이지 묶음, PTZ · 마스킹 = privacyRequested(이 카메라), 진단 = camera.diagnose, 이벤트 = settings.open event_rules, 영상 = 비활성(서버 준비 중) | Handlers.S10NavPickSwitchesSectionOrOpensScreen |
| 6 | `n.pick`(시스템 메뉴 4) | 다른 화면 | ✓ settings.open storage · cluster · roles · shortcuts | 같은 시험 |
| 7 | `openReplace` | dlg = replace | ✓ `S10-10` → `askReplace()` | Handlers.S10ReplaceDialogCancel |
| 8 | `toggleBasic` | basic 반전 · 변경됨 · ▲ 경고 · 인증 방식 | ✓ `S10-sec-basic`(서버가 `allow_basic_auth` 를 돌려줄 때) | Handlers.S10ToggleBasicWarnsAndSaves · S10SwitchesLockWhenServerLacksField |
| 9 | `toggleLadder` | ladder 반전 | ✓ `S10-03-ladder` → `ladder_large_record` | Handlers.S10ChannelSwitchesTransportAndSegmentSteps |
| 10 | `toggleFast` | fast 반전 | ✓ `S10-03-fast` → `fast_start` | 같은 시험 |
| 11 | `t.pick`(TCP · UDP · 멀티캐스트) | transport | ✓ TCP · UDP · 멀티캐스트(`multicast`) | 같은 시험 |
| 12 | `segDown` | max(1, seg−1) · segActual/PerDay/Index | ✓ `S10-05-down` | 같은 시험(1 에서 멈춤 · 실제 · 하루 · 인덱스 글) |
| 13 | `segUp` | min(60, seg+1) · segActual/PerDay/Index | ✓ `S10-05-up` | 같은 시험(60 에서 멈춤 · 통계 글) |
| 14 | `p.pick`(빠른 선택 7) | seg = v · 통계 | ✓ `S10-05-p<v>` | 같은 시험(6초 = 6.0~7.0초 · 약 13,300개 · 0.9 MB/일) · CameraSettingsTest.SaveFailureKeepsChangesUntilRetry |
| 15 | `openGroup` | dlg = group | ✓ `S10-05-group`(다시 열기도 단추로) | Handlers.S10GroupDialogCancelConfirmAndCancelPending |
| 16 | `cancelGroup` | group = false | ✓ `S10-05-group-cancel` | 같은 시험 |
| 17 | `m.pick`(모드 4) | 끄기 = dlg off, 그 밖 = mode | ✓ `S10-04-<mode>` | Handlers.S10ModesBrushesAndOffDialogCancel |
| 18 | `br.pick`(붓 3) | brush | ✓ `S10-04-brush-*` | 같은 시험 · CameraSettingsTest.SchedulePaintsOnlyInScheduleMode |
| 19 | `c.paint`(7×24 칸) | 스케줄 모드에서만 칠함 | ✓ `S10-04-grid`(끌어 칠하기 포함) | 같은 시험 |
| 20 | `openAudio` | dlg = audio | ✓ `S10-06-audio` → `askAudioUnlock()`(다시 열기도 단추로) | Handlers.S10AudioUnlockRequestSendsBasis |
| 21 | `toggleDual` | dual 반전 · 라벨 · 합계 ×2 | ✓ `S10-07-dual` — 라벨 "NODE-B 도 녹화" ↔ "꺼짐", `S10-09-total` "2.59 TB · 이중 녹화 ×2" ↔ "1.30 TB" | Handlers.S10ToggleDualChangesLabel · S10DualLabelWithoutClusterInfo |
| 22 | `closeDlg`(녹화 끄기 ✕) | dlg = null | ✓ DangerConfirm 창 닫기 · Esc | Handlers.S10ModesBrushesAndOffDialogCancel(close()) |
| 23 | `closeDlg`(녹화 끄기 취소) | dlg = null · 모드 그대로 | ✓ `dangerCancel` | Handlers.S10ModesBrushesAndOffDialogCancel |
| 24 | `confirmOff` | mode = off · recLabel "○ 녹화 꺼짐"(즉시, 저장 때 서버 반영) | ✓ 사유 + 카메라 이름 일치 뒤 `dangerExecute` — REC 글은 초안 모드 | Handlers.S10ConfirmOffSwitchesRecLabelBeforeSave · CameraSettingsTest.RecordingOffNeedsDangerConfirm(확인 직후 · 저장 뒤 모두) |
| 25 | `closeDlg`(그룹 ✕) | dlg = null | ✓ 창 닫기 | Handlers.S10GroupDialogCancelConfirmAndCancelPending(close()) |
| 26 | `closeDlg`(그룹 취소) | dlg = null | ✓ `S10-05-dialog-cancel` | Handlers.S10GroupDialogCancelConfirmAndCancelPending |
| 27 | `confirmGroup` | group = true | ✓ `S10-05-dialog-apply` | 같은 시험 · CameraSettingsTest.GroupApplySendsSegmentToOtherMembersOnSave |
| 28 | `closeDlg`(녹음 ✕) | dlg = null | ✓ 창 닫기 | Handlers.S10AudioUnlockRequestSendsBasis(close() · 보내지 않음) |
| 29 | `closeDlg`(녹음 취소) | dlg = null | ✓ `S10-06-cancel`(아무것도 보내지 않음) | Handlers.S10AudioUnlockRequestSendsBasis |
| 30 | `closeDlg`(요청 보내기) | dlg = null | ✓ `S10-06-send` — 실제로 PUT `{site_type, audio_policy, audio_basis, current_password}` 을 보내고 성공이면 닫힘 · 실패는 대화 상자 안에 | 같은 시험 |
| 31 | `closeDlg`(장치 교체 ✕) | dlg = null | ✓ 창 닫기 | Handlers.S10ReplaceDialogCancel(close() · 보내지 않음) |
| 32 | `closeDlg`(장치 교체 취소) | dlg = null | ✓ `S10-10-cancel` | Handlers.S10ReplaceDialogCancel |
| 33 | `closeDlg`(조사 시작) | dlg = null | ✓ `S10-10-start` — POST /cameras/{id}/replace, 성공이면 닫고 다시 불러옴 · 404 면 서버 준비 중 | CameraSettingsTest.ReplaceShowsServerPendingFromRealCall |
| — | `setTheme`(AppBar) | 테마 | 공용(AppBar) | — |

## 핸들러 대조 — Privacy.dc.html(onClick 14)

| # | DCLogic 핸들러 | 상태 전환 | 구현 | 시험 |
|---|---|---|---|---|
| 1 | `revert` | 초안 = 기준 | ✓ `S22-revert` | Handlers.S22ToolsSelectDeleteAndRevert |
| 2 | `save` | 기준 = 초안(바꾼 것이 없어도 단추는 기본 모양) | ✓ `S22-save` → PUT {privacy_masks, ptz_limits}, 변경 0 이면 보내지 않음 | Handlers.S22LiveUnmaskAndResolutionConfirmSave · S22UnmaskHoldersHomePresetAndSavedButton · S22SaveFailureBandRetryAndDiscard |
| 3 | `confirmRes` | resChanged = false · 표시 "· 확인됨" | ✓ `S22-06-confirm` — 초안의 resolution_review 를 비움(저장 때 반영 · 감사) | 같은 시험 |
| 4 | `t.pick`(도구 3) | tool | ✓ `S22-01-select/rect/poly` (+ V · R · P) | Handlers.S22ToolsSelectDeleteAndRevert |
| 5 | `delMask` | 고른 마스크 지움 · 다음 것 고름 | ✓ `S22-01-delete`(+ Del) | 같은 시험 |
| 6 | `m.pick`(영상 위 마스크) | sel | ✓ `S22-01-canvas` 선택 도구로 누름 | 같은 시험 |
| 7 | `sc.toggle`(범위 3) | live · play · exp 반전 · 내보내기 경고 | ✓ `S22-02-live/playback/export` | Handlers.S22ScopeSwitches |
| 8 | `openBurn` | dlg = burn | ✓ `S22-02-burn` → DangerConfirm | Handlers.S22BurnInDialogFlow |
| 9 | `cancelBurn` | burn = false | ✓ `S22-02-burn-cancel` | 같은 시험 |
| 10 | `r.pick`(목록 행) | sel | ✓ `S22-01-list` 행을 누름 | Handlers.S22ToolsSelectDeleteAndRevert(viewport 클릭) |
| 11 | `toggleLiveUnmask` | liveUnmask 반전 · "허용"/"허용 안 함" | ✓ `S22-03-live` → privacy_masks.live_unmask | Handlers.S22LiveUnmaskAndResolutionConfirmSave |
| 12 | `closeDlg`(원본 ✕) | dlg = null | ✓ 창 닫기 · Esc | Handlers.S22BurnInDialogFlow(close()) |
| 13 | `closeDlg`(원본 취소) | dlg = null | ✓ `dangerCancel` | Handlers.S22BurnInDialogFlow |
| 14 | `confirmBurn` | burn = true | ✓ 사유 + 이름 일치 뒤 실행 | 같은 시험 · CameraSettingsTest.PrivacyBurnInConfirmAndSaveWhenServerSupportsIt |
| — | (와이어프레임 링크) 설정 메뉴 · [카메라 설정] | 다른 화면 | ✓ `S22-nav-*` — 카메라 묶음은 cameraSettingsRequested(같은 카메라 · 묶음), 시스템은 settings.open | Handlers.S22NavAndPresetChips |
| — | (칩) 허용 프리셋 | — | ✓ `S22-04-preset-<token>` 켜고 끄기 | 같은 시험 |

## 화면 상태 6종

| 상태 | S10 | S22 |
|---|---|---|
| 불러오는 중 | `S10-state` loading(회색 자리표시) (Handlers.S10LoadingThenErrorAndRetry) | `S22-state` loading (Handlers.S22LoadingThenErrorAndRetry) |
| 빈 상태 | 카메라 0대 → "등록된 카메라가 없습니다" + [카메라 추가](camera.add) (CameraSettingsTest.EmptyCameraListShowsAddAction) | 같음 |
| 오류 | 원인 + 다시 시도(목록 · 상세) (Handlers.S10LoadingThenErrorAndRetry) | 같음 (Handlers.S22LoadingThenErrorAndRetry) |
| 권한 없음 | 403 → no_permission(camera.manage) · 권한이 없으면 읽기 전용(모든 칸 · 스위치 비활성 + "권한: camera.manage 필요" 툴팁, 상태 칩 "읽기 전용") (Handlers.S10ReadOnlyWithoutPermission · CameraSettingsTest.ForbiddenSaveTurnsReadOnly) | 같음(캔버스 · 프리셋 칩 읽기 전용) (Handlers.S22ReadOnlyWithoutPermission) |
| 서버 전환 중 | 칸 · 스위치 · 카메라 고르기 잠김 + 툴팁 "서버 전환 중 · 변경 잠김", 상태 칩 "● 저장 잠김 · 서버 전환 중"; 저장을 누르면 "● 저장 대기 · 전환 뒤 보냄" → 전환 끝나면 한 번 보냄 (Handlers.S10ServerSwitchingLocksAndResendsSave) | 같음 + 캔버스 읽기 전용 · 프리셋 칩 잠김 (Handlers.S22ServerSwitchingQueuesSave) |
| 저장 실패 | ✕ 저장 실패 띠 · 변경 n개 유지 + [다시 시도] [버리기] (CameraSettingsTest.SaveFailureKeepsChangesUntilRetry) | 같음 (Handlers.S22SaveFailureBandRetryAndDiscard) |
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
| GET `/users` · GET `/users/{id}/effective?camera=` 의 `effective_perms`(비트) | PRD(응답 모양 없음) | UNMASK 보유자 수 = UNMASK(256) 비트가 있는 활성 사용자 수. 응답 키 이름(`effective_perms`, GET /cameras 와 같은 이름)을 PRD 에 적어 달라. 사용자가 많으면 카메라별 보유자 수 엔드포인트가 낫다 |
| `rtsp_transport: "multicast"` | PRD 는 tcp · udp(멀티캐스트는 2단계 이후 선택) | 단추는 켜져 있고 이 값으로 보낸다 — 서버가 받을 때까지 저장은 400(실패 띠) |
| 진단 `channels.record.last_segment_us` | **PRD 에 없음** — S10 머리 REC "세그먼트 n초 전 닫힘" | 마지막 세그먼트를 닫은 시각(epoch µs). 없으면 "녹화 채널 수신 중" |
| 카메라 `retention_policy_days` | **PRD 에 없음** — 운영 방침(시행령 제25조) 보관 기간 | 보존 일수 상한 · "· 운영 방침" 표시. 지역 운영 방침에서 내려받는 값이면 카메라 응답에 실어 달라 |
| `privacy_masks.preset` · `ptz_limits.home_preset` | **PRD 에 없음** — S22 영상 판 "프리셋 1 정문 전경" · 홈 복귀 "· 프리셋 1" | 마스크를 그린 PTZ 프리셋 token · 홈 복귀 프리셋 token. 없으면 표시하지 않는다 |

## 공용 변경 요청

- **설정 작업 공간 왼쪽 목록(MainWindow `settings_nav_`)** — 와이어프레임은 설정 메뉴 하나(카메라 7 · 시스템 4)뿐이라, 이 화면은 install.cpp 에서 `settingsPageOpened` 를 받아 camera · privacy 페이지가 열려 있는 동안 `findChild("settingsNav")` 를 숨긴다(공용 파일은 고치지 않음). 공용에 정식 API(예: `addSettingsPage(..., {.own_nav = true})` 또는 `setSettingsNavVisible`)를 두어 달라 — 그러면 이 우회를 지운다. 숨긴 동안 CameraNav 에 없는 설정 페이지(카메라 추가 · 지역 · 그룹 등)는 메뉴 막대 · 명령 검색으로 간다.
- **조립(app)의 `ctx.live` 가 `AppLiveSource*`(구체 형)** 라 화면 grab 에서 가짜 라이브 소스를 넣을 수 없다 — `ILiveSource*` 로 넓혀 주면 대조 시험이 페이지를 다시 등록하지 않아도 된다.
- **공용 아이콘(res/icons)** 에 trash · lock · arrows-left-right(Phosphor)가 없어 이 폴더에서 선으로 그린다(`glyphIcon` · 칩은 `glyphChipLabel`). 공용 세트에 넣어 주면 바꾼다.
- **ui::kit 세그먼트 틀 · 아이콘 칩** — `.seg` 틀(`segFrame`)과 아이콘 칩(`glyphChipLabel`)을 이 폴더에 두었다. 다른 화면도 같은 모양이면 kit 으로 옮기기를 제안.
- **설정 페이지 · 의도 등록 여부** 는 `MainWindow::settingsPageIds()` · `ScreenHost::hasIntent()` 로 판정한다(install.cpp, 공용 파일은 고치지 않음). 페이지가 나중에 등록돼도 보일 때마다 다시 판정한다.
- **ui::kit 스위치** 가 없어 이 폴더에 `SwitchButton` 을 두었다(다른 화면 S8-06 · S12 등도 같은 모양을 쓴다) — kit 으로 옮기기를 제안.
- **Toolbar `?` 자리**: kit 은 `?` 를 도구줄 오른쪽 끝에 두지만 와이어프레임은 화면 이름 바로 뒤다. 이 화면은 와이어프레임대로 이름 뒤에 둔다.
- 설정 페이지 id `event_rules` · `storage` · `cluster` · `shortcuts` 는 아직 등록되지 않았다 — 등록되면 메뉴가 그 페이지로 간다(지금은 설정 작업 공간만 연다).

## 남은 차이

- 위 3차 표의 필드(`last_segment_us` · `retention_policy_days` · `privacy_masks.preset` · `ptz_limits.home_preset` · `effective_perms` · `multicast`)는 서버가 돌려줄 때만 와이어프레임 글이 된다 — 없으면 각각 "녹화 채널 수신 중" · 상한 없는 "N일" · 프리셋 표시 없음 · "2분 뒤" · "UNMASK · 역할 · 권한" · 저장 400.
- S22-04 틸트: 와이어프레임 "-5 ~ -60"(최소 > 최대)은 값 오류로 판정, 클라이언트는 "-60 ~ -5"(3차 표).
- S22 영상 판: 영상은 녹화 비율(16:9)을 지켜 판 안에 위아래 여백이 생긴다(와이어프레임은 판을 꽉 채운 그림). 대조 grab 의 영상은 ffmpeg testsrc 색 막대다.
- 대조 grab 의 시스템 메뉴(저장소 · 이중화 · 역할 · 단축키)는 S10 에서 흐리다 — 시험 창에 그 설정 페이지가 없어서(화면 준비 중 판정). S22 grab 은 페이지를 가짜 라이브 소스로 다시 등록해 링크 판정이 없다.
- 주 창 왼쪽의 빈 기본 도크 자리(약 50px)는 공용 MainWindow 몫(이 화면 밖).
- E2E 시나리오 `s10-camera-settings.json` 은 실서버 REC 글을 "● REC · 녹화 채널 수신 중" 으로 기다린다 — 서버가 `last_segment_us` 를 내기 시작하면 "● REC · 세그먼트" 로 바꿔야 한다.

비교 이미지(3차): `build/check/fidelity/cmp-s10-v3.png` · `cmp-s10-sec-v3.png` · `cmp-s22-v3.png`(2차: `-v2`).

## 헤디드 E2E 시나리오(돌리지 않음)

- `apps/nvr-client/e2e/scenarios/s10-camera-settings.json` — 설정 메뉴 · 경로 · 세그먼트 · 녹화 끄기 확인 · 저장 · 보안 · 계정 묶음 · 메뉴로 PTZ · 마스킹
- `apps/nvr-client/e2e/scenarios/s22-privacy.json` — 서버 준비 중 판정 · S22-06 · 라이브 해제 · 그리기 · 원본 입히기 확인 · 메뉴로 카메라 설정
- `apps/nvr-client/e2e/scenarios/sb10-camera-replace.json` — SB10 카메라 교체: 장치 교체 대화 상자 → 조사 시작(2단계) → 마스크 재확인(S22-06) → 카메라 설정 복귀
