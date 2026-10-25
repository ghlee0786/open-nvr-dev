# DECISIONS — c15 S10 카메라 설정 / S22 프라이버시 마스킹 · PTZ 제한

## 1. 캔버스의 페이지 안 설정 메뉴(일반 · 스트림 · 녹화 · 이벤트 · PTZ · 영상 · 보안 · 진단)를 어떻게 옮기나
- options: (a) 캔버스처럼 페이지 안 왼쪽 메뉴를 하나 더 둔다 (b) 설정 작업 공간의 왼쪽 목록(이미 있음) + 카메라 목록 + 한 장으로 스크롤되는 상세(카드 여러 개)
- chosen: (b). 상세는 위에서부터 머리 카드 · [채널 | 세그먼트] · 녹화 모드 · [버퍼 | 암호 | 이벤트 · 사용량] · [일반 · 장치 | 보안 · 계정] 순서.
  "PTZ · 마스킹" 은 별도 설정 페이지 privacy, "진단" 은 머리 카드의 [스트림 진단](camera.diagnose), "이벤트" 는 이벤트 규칙 카드(다른 카드)의 몫.
- why: 설정 작업 공간(c1)이 이미 왼쪽 목록을 그리고, 목표가 "카메라 목록 + 상세" 를 요구했다. 메뉴를 하나 더 두면 세 겹 목록이 된다.
- effect: 캔버스 첫 화면(스트림 · 녹화 묶음)과 위쪽 배치는 같고, 일반 · 보안 카드는 스크롤 아래에 있다. 탭으로 나누려면 buildDetail 의 줄을 QTabWidget 페이지로 옮기면 된다.

## 2. 저장 요청 모양(PUT /cameras/{id} 와 PUT /cameras/{id}/recording)
- options: (a) 카메라 필드는 PUT /cameras, 녹화 설정은 PUT /recording 두 번 (b) PUT /cameras/{id} 한 번에 바뀐 카메라 필드 + recording 전체
- chosen: (b). 녹화 끄기 사유는 본문 `reason` 에 싣는다(지금 서버는 모르는 키를 무시).
- why: 캔버스 도움말 "일부만 반영되는 일은 없습니다(한 번에 적용)". 서버 PUT /cameras 가 본문 최상위 키로 덮고 checkRecording 까지 검사하므로 한 요청으로 원자적이다.
- effect: 감사 기록이 camera.recording 대신 camera.update 로 남는다. 서버 필요: PUT /cameras/{id} 가 `reason` 을 받아 감사 detail 에 남기기 · recording 변경을 camera.recording 감사로도 쓰기.
  두 요청으로 바꾸려면 savePatch 를 둘로 나누면 된다. 그룹 일괄 적용만 다른 카메라마다 PUT /recording {segment_seconds}.

## 3. 바꾼 것이 있을 때 다른 카메라로 옮기기
- options: (a) 저장 · 버리기 · 취소를 묻는 창 (b) 저장하거나 되돌릴 때까지 카메라 목록을 잠근다
- chosen: (b) — 목록 비활성 + 툴팁 "저장하거나 되돌린 뒤 다른 카메라를 고릅니다".
- why: 변경을 잃지 않고 모달 창을 하나 줄인다(시험 · E2E 도 단순).
- effect: 설정 작업 공간의 다른 페이지로 가는 것은 막지 않는다(페이지는 남아 있어 돌아오면 그대로). 묻는 창이 필요하면 setCamera 에서 dirty 일 때 QMessageBox 로 바꾼다.

## 4. 서버에 없는 S10 항목
- options: (a) 칸을 숨긴다 (b) 칸은 보이되 끄고 "서버 준비 중 — <필드>" 툴팁 · 도움말
- chosen: (b). 해당: 녹음 [해제 요청…](audio_policy · 승인 흐름), Basic 허용(allow_basic_auth), 멀티캐스트 전송(rtsp_transport 는 tcp|udp 만),
  이벤트 저장 대상 목록 · 업로드 대기 수(event_targets — 지금 값만 글로), 장치 교체(POST /cameras/{id}/replace — 누르면 실제로 불러 404 → 대화 상자에 서버 준비 중).
  빠른 시작 · 큰 타일 자동 전환 스위치는 서버 설정 필드가 없고 그리드가 정하므로 넣지 않았다(사다리 표에 라이브 · 녹화 해상도만).
- why: 가짜 데이터 없이 캔버스의 자리를 지킨다. 장치 교체만 POST 라 실제 호출로 판정하고, 나머지는 GET /cameras/{id} 응답에 필드가 없는 것으로 판정한다.
- effect: 서버 필요: `allow_basic_auth` · `audio_policy`/`site_type`/`audio_basis` 와 해제 요청 · 승인 · `GET /api/v1/event-targets`(업로드 대기 수 포함) · `POST /api/v1/cameras/{id}/replace` · 운영 방침 보존 상한.
  필드가 생기면 그 칸의 setEnabled(false) 를 풀고 setDraft 를 붙인다.

## 5. S22 저장 판정 — 서버가 모르는 키를 조용히 버림
- options: (a) PUT 200 이면 저장된 것으로 본다 (b) GET /cameras/{id} 응답에 privacy_masks(PTZ 카메라면 ptz_limits)가 없으면 서버 준비 중으로 보고 저장을 잠근다
- chosen: (b). 저장 응답에도 필드가 없으면 "서버 준비 중 · 저장하지 않았습니다" 실패로 본다.
- why: 서버 PUT /cameras 는 merged() 로 모르는 키를 버리고 200 을 돌려준다 — (a) 면 저장되지 않은 마스크를 "저장됨" 으로 보인다.
- effect: 마스크 편집 · 적용 범위 · PTZ 제한 칸은 그대로 쓸 수 있고(사용자 입력일 뿐 가짜 데이터가 아님) 위에 "▲ 서버 준비 중" 띠(objectName S22-pending, property screenState=server_pending)가 붙는다.
  서버 필요: cameras.privacy_masks `{masks:[{id,name,kind:rect|polygon,points:[[x,y]…] (0~1)}], scopes:{live,playback,export}, burn_in}` ·
  cameras.ptz_limits `{pan:[min,max], tilt:[min,max], home_return_s, presets:[token…]|null}` · 해상도 변경 감지 · UNMASK 권한 · 해제 기록.

## 6. S22 의 마스크 해제 · 해상도 변경 재확인
- options: (a) 캔버스 그대로 그리고 값은 비운다 (b) 마스크 해제는 ScreenState 서버 준비 중 카드, 해상도 변경 띠(S22-06)는 서버가 알려 줄 때까지 그리지 않는다
- chosen: (b).
- why: UNMASK 권한은 서버 권한 목록(kGlobalAll)에 없고, 해상도 변경은 서버가 감지해 알려야 하는 상태라 클라이언트가 지어낼 수 없다.
- effect: 서버가 상태를 주면 S22-03 내용 · S22-06 띠를 더한다.

## 7. PTZ 허용 프리셋 "모두 허용" 과 "하나도 없음" 의 구분
- options: (a) 빈 목록 = 제한 없음 (b) presets 가 null 이면 제한 없음, 배열이면 그 목록만(빈 배열 = 프리셋 이동 금지)
- chosen: (b) — PtzLimits.restrict_presets. 모두 켜면 다시 null(제한 없음)로.
- why: (a) 는 마지막 프리셋을 끄면 "모두 허용" 으로 뒤집힌다.
- effect: 서버 계약을 정할 때 이 모양을 제안한다(서버 필요 항목에 포함).

## 8. 마스크 지우기 아이콘
- options: (a) res/icons/trash.svg 를 더한다 (b) 글자 버튼 "지우기" + 툴팁 "고른 마스크 지우기 (Del)"
- chosen: (b).
- why: 이 작업이 고칠 수 있는 경로가 camera_settings 아래뿐이라 res/icons 에 파일을 더할 수 없다.
- effect: 아이콘이 필요하면 res/icons/trash.svg(Phosphor 원본)를 더하고 ghostButton 을 kit::iconButton("trash", …)로 바꾼다.

## 9. 사각형 그리기의 "누르기만"
- options: (a) 끌어야만 그린다 (b) 끌지 않고 누르면 그 자리에 영상 대비 20% 정사각 비율 사각형
- chosen: (b).
- why: 키보드 · 시험 드라이버(drag 는 위젯 사이만 지원)로도 마스크를 놓을 수 있고, 작은 실수 끌기(4px 미만)로 점 같은 마스크가 생기지 않는다.
- effect: MaskCanvas::kDefaultRect 로 크기를 바꾼다.

## 10. 화면 공용 부품
- options: (a) 카드 · 색조 · 구획 단추를 새로 만든다 (b) 스트림 진단 화면의 health_widgets(Card · setTone · segButton · healthStyle)를 그대로 쓰고 칩 · 카드 머리만 settings_widgets 에 둔다
- chosen: (b).
- why: 같은 모양을 두 번 만들지 않는다. health 모듈은 고치지 않고 읽기만 한다.
- effect: 둘이 함께 쓰는 부품이 늘면 ui/kit 으로 옮기는 것이 맞다(이 카드의 경로 밖이라 옮기지 않았다).
