# S8 카메라 검색 · S9 기능 조사 — 대조 기록

## 1. 기준
- 보드: `Discovery.dc.html`(S8 카메라 검색(Discovery)) · `Probe.dc.html`(S9 기능 조사 · 채널 선택) · 캔버스 1440×900 · 배율 1
  (클라이언트 PNG 해상도에서 읽음). canvas.json 메모 `n_s8` · `n_s9`.
- 문서: [설계 문서](../2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md) "S8 카메라 검색 · S9 기능 조사" 표 · 공통 규칙 ·
  SB1, [디자인 시스템](../2026-10-24-nvr-디자인-시스템.md) 3절(의미 색 · 모양) · 4 · 5절(글자 · 간격) · 11절(버튼 · 표 · 배지 · `?`),
  PRD R5.1 · R5.2 · R15(allow_basic_auth) · R20.1(ladder) · API 표(`/discovery/*` · `POST /cameras`).
- 클라이언트: 브랜치 `cs/s8-discovery`, 폴더 `apps/nvr-client/src/screens/discovery`.
- 화면 없이 대조: `tests/screens_discovery/discovery_fidelity_test.cpp` — 가짜 서버(FakeHttpServer, listen(0))에 캔버스와 같은
  10대(+ 직접 입력 3대) · NIC 목록(NODE-A eth1 · eth2) · 조사 진행 작업(Axis · Hikvision 은 진행 중에 머문다)을 두고 AppBar(설정
  작업 공간 — 실제 앱에서 카메라 추가는 설정 페이지) + 마법사를 1440×900 offscreen 으로 띄워 상태마다 화면 글을 단언하고 PNG 를
  남긴다. 캔버스끼리 데이터가 다른 곳(S8 위치 '주차장' ↔ S9 '주차', S8 모델 'DS-2CD2387G2-LU' ↔ S9 'DS-2CD2387')은 보드마다
  그 보드의 값으로 띄운다.
  ```powershell
  $env:QT_QPA_FONTDIR="C:\Windows\Fonts"   # offscreen 에 한글 글꼴
  $env:NVR_TEST_GRAB_DIR="<폴더>"
  ctest --test-dir build/check -C Release -R "^DiscoveryFidelity" --output-on-failure
  powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board Discovery -Client <폴더>\discovery-result.png
  powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board Discovery -State "망 다름" -Client <폴더>\discovery-net.png
  powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board Probe -State 잠금 -Client <폴더>\probe-locked.png
  ```

## 2. 요소 대조표

| 요소 ID | 이름 | 있음/없음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` 도움말 | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| 머리 | 카메라 추가 · ? · 요약 · 닫기 | 있음 | 같음 | 카드 S8 1280 · S9 1320 | 같음 | pn · ln2 · tx3 | — | S8 · S9 따로 | 고침 | 닫기는 `x` 아이콘 고스트(글리프 ✕ 였음), S9 너비 1320, 단계별 도움말 제목 "S8 카메라 추가"/"S9 기능 조사" |
| 머리 | 상태 미리보기 세그먼트 | 없음 | — | — | — | — | — | — | 남김 | 캔버스 전용 미리보기 컨트롤 |
| S8-01 | 마법사 5단계 | 있음 | 같음 | 점 22 · 구분선 28 | 같음 | ac · inv / okb · ok · okt / ln3 · tx3 | 완료 = 그린 체크(글리프 아님) | 없음(캔버스도 없음) | 고침 | 캔버스에 없던 `?` 를 뺐다, 체크를 StepDot 이 선으로 그린다 |
| S8-02 | 검색 방식 · 입력 · [다시 검색]/[중지] · 상태 | 있음 | 같음(2차: 상태 덩어리를 오른쪽 끝에) | IP 120 · 포트 64(고정폭) | 같음 | 상태 okt · tx2 · ac · rect | 아이콘(check-circle-fill · circle · circle-notch · x-circle-fill) + 굵은 낱말 + 흐린 설명, 검색 중 진행 막대(rs · ac) | 있음 | 고침 | 이전엔 한 줄 글("✓ 완료 …")·색 없음, [다시 검색] 에 arrows-clockwise 아이콘 |
| S8-03 | 검색 위치(서버 NIC) | 있음 | 같음 | ≥170, 글에 맞춤 | "서버 NODE-A · eth1 10.0.0.0/16" | — | 목록을 못 받으면 비활성 + 툴팁(서버 준비 중 · 권한 · 오류) | 있음 | 고침(3차) | `GET /api/v1/system/nics` 로 채우고 고른 NIC 을 검색 본문 `nic` 으로. 답을 받은 뒤 자동 검색 |
| S8-03 | 망 다름 줄 | 있음 | 같음(margin 12 16 0) | — | "망 다름 · eth1 10.0.0.0/16 · 대상 192.168.10.0/24" · [eth2 로 다시 검색] · [IP 범위로 검색] | wb · wl · evt | triangle-fill + 글 | "망 다름" | 고침(3차) | 응답 0 + 고른 NIC 이 카메라 대역(`camera_subnets`)에 닿지 않을 때. 상태 "⚠ 응답 0 · 망 다름", 빈 상태 "이 대역에서 응답 없음" · "대상 … · eth1 에서 닿지 않음" |
| S8-04 | 결과 표 | 있음 | 같음 | 열 36·140·120·150·150·100·1fr·190, 머리 34 · 행 36 | 같음 | 고른 행 sel · 등록됨 tx4 · MAC tx3 · Scopes tx2 | 체크 상자(직접 그림) · 고를 수 없으면 "—" | S8-04 · S8-05 | 고침 | 체크 상자가 안 보이던 문제 · 코드로 고른 것이 표에 안 따라가던 문제 고침, 전체 선택을 머리 첫 칸으로, IP · MAC 고정폭, ONVIF 칩(ln3 테두리), 테두리 없는 표 |
| S8-04 | 결과 머리 "n 표시 · 등록됨 숨김" · 등록됨 숨기기 | 있음 | 같음 | 상자 14 | 캔버스 글 그대로("9 표시 · 등록됨 숨김" · "11 표시" · "수집 중 · n") | tx3 · 켬 ac 채움 + inv 체크 | 직접 그린 체크 상자(`CheckBox`) | — | 고침(3차) | 등록됨 숨기기 · 전체 선택을 표 행 체크와 같은 모양으로(이전 어두운 테두리 + 흰 ✓) |
| S8-04 | 검색 중 줄 "응답 기다리는 중…" · 수집 중 줄 | 있음 | 마지막 줄 바로 밑 | — | 같음 | tx3 · ln | — | — | 고침 | 이전엔 표가 비면 불러오는 중 카드. 2차: 폴링마다 응답한 카메라를 표에 쌓는다("수집 중 · 4" · "응답 4") — 이번 검색이 모은 줄만, 끝나면 앞 결과와 합친다 |
| S8-04 | 빈 상태(0대) | 있음 | 같음 | 점선 틀 · 아이콘 32 | "응답한 카메라가 없습니다" + 고정폭 설명 | ln3 · tx4 | 돋보기 안 '−'(`EmptySearchIcon`, 캔버스 magnifying-glass-minus) | "응답이 없을 때" | 고침(3차) | [IP 범위로 검색](주) · [직접 입력](보조) 두 버튼, 결과 머리 숨김. 등록된 것만 응답했으면 [등록됨 보이기] |
| S8-05 | 비고 | 있음 | 같음 | 190 | 기호 뺀 글 | 신규 okt · 주의 evt · 불가 rect · 정보 tx2 · 등록됨 tx4 | 주의 = triangle-fill, 불가 = x-circle-fill 아이콘(글리프 ⚠ ✕ 아님) | 있음 | 고침 | 멀티 센서 글 "멀티 센서 → n대"(캔버스) |
| S8-05 | 기본 비밀번호 의심 | 있음 | 같음 | — | "기본 비밀번호 의심" | evt | triangle-fill + 글 | 있음 | 고침(2차) | 서버가 `default_password: true` 를 주면(검색 · 조사 결과). 응답 없음 · 계정 · 잠김 다음, 시각 오차보다 앞. 표 렌더링 시험 DefaultPasswordNoteInTable(3차) |
| S8-06 | 공통 계정 · 선택 n대 | 있음 | 같음 | 사용자 150 · 비밀번호 170 | 같음 | lb tx2 | — | 있음 | 고침 | 라벨을 .lb(12 · tx2)로 |
| S8-06 | Basic 허용 스위치 | 있음 | 같음 | 34×20 · 손잡이 14 | 꺼짐 "꺼짐 · Digest"(tx3) / 켬 "허용 · 평문 자격 증명 · 감사 기록"(evt 600) | rs · ln3 · tx3 / ac · inv | 켬 = triangle-fill + 글 | 있음 | 고침 | 이전 서버 준비 중 체크 상자 → 스위치, 등록 본문 `allow_basic_auth: true`(PRD R15) |
| S8-cancel · S8-next | 취소 · 다음: 기능 조사 · n대 | 있음 | 같음 | 28 | 같음 | 주 · 고스트 | 비활성 45% + 툴팁(고르세요 · 검색 중 · 권한) | — | 고침 | 검색 중에는 잠김(DCLogic selCount=0) |
| S9-01 | 조사 단계 표 | 있음 | 같음 | 카메라 170 · 단계 ≥46 · 상태 110 · 행 44 | 이름 600 + 고정폭 주소 | okt · evt · rect · ac · tx4 | check-circle-fill · triangle-fill · x-circle-fill · circle-notch · · · — + 칸 아래 ms, 실패 칸 아래 HTTP 코드('401' · '423'), 상태 칸 아이콘 + 글(잠김도 x-circle-fill — 캔버스 '✕ 잠김') | 있음 | 고침(3차) | 표가 줄어 2.5줄만 보이던 것 → 줄 수만큼, 본문은 캔버스처럼 함께 굴림. 선택 행 sel + 왼쪽 ac 2px. 2차: 이름 규칙 "<제조사> <모델>"(캔버스 "Hikvision DS-2CD2387" · "Axis P3268-LVE"), 같은 기종이 둘 이상이면 "<위치> <모델>"(캔버스 "주차 XNO-8082R"), 잘리면 툴팁. 단계 진행 중(…, circle-notch ac) · 상태 "… n/10" · 단계 ms 합 "완료 · 0.7초". 3차: 조사 진행 작업(202 `probe_id` → `GET /discovery/probe/{id}` 폴링)으로 단계 ✓ · … · ms 가 쌓이고 n = 진행 중인 단계 번호(캔버스 Hikvision '… 4/10'), 조사 요청 실패는 "조사 오류"(rect) · "서버 준비 중" · "권한 없음" + 원인 툴팁. 4차(U-046 S9 · 총괄 결정 ②): 3차의 진행 작업 폴링은 PRD 에 없는 길이라 지움 — 조사는 동기(`POST /discovery/probe`, PRD R12)라 캔버스의 단계 진행('… n/10')은 그리지 않고, 조사 중에는 "조사 중 · n초"(circle-notch ac · 1초마다 · 상한 툴팁) · [조사 취소](S9-01-cancel → "취소됨") · 클라이언트 시간 초과 "시간 초과"(rect), 응답이 오면 단계 ✓ · ms 를 그린다 |
| S9-01 | 재조사 | 있음 | 같음 | 작게 24 | 같음 | 고스트 | — | — | 같음 | |
| S9-02 | 인증 실패 | 있음 | 같음(두 줄로 감김 — 캔버스도 [배치만] 이 둘째 줄) | — | "인증 실패" · 이름 + 고정폭 흐린 주소 · 칩 "401 · 2회 · 재시도 멈춤" | bb · bl · rect | x-circle-fill + 글 | S9-02 | 고침(3차) | 설계 S9-02 '401 2회면 자동 재시도 중지' — 401 을 한 번 받으면 같은 계정으로 한 번 더 묻고 2회째에 멈춘다(계정을 바꾸면 다시 센다) |
| S9-02 | 조사 오류 줄 | 있음(캔버스 없음 — 공통 규칙 '오류: 원인 + 다시 시도') | 인증 줄 자리 | — | "조사하지 못했습니다" · 이름 · 칩 "HTTP 500 · <원인>" · [다시 조사] · [배치만] | bb · bl · rect | x-circle-fill | — | 고침(3차) | 모든 카메라가 404 · 403 이면 줄 대신 화면 상태 카드 `S9-01-state`(서버 준비 중 · 권한 없음) |
| S9-01 | basic_only 줄 | 있음(캔버스 없음 — 설계 S9-01 · 569) | 조사 표 아래 | — | "Basic 인증만 지원" · 이름 · 칩 basic_only · [이 카메라 Basic 허용] ↔ "허용 · 평문 자격 증명 · 감사 기록" + [허용 취소] | wb · wl · evt | triangle-fill, 상태 칸 "basic_only"(evt) | 있음 | 고침(3차) | 조사 결과 `basic_only: true`(또는 `rtsp_auth: "basic"`). 허용한 카메라만 `allow_basic_auth` 로 등록, 아니면 접속 정보만(바닥 "Basic 을 허용하지 않은 n대는 배치만 진행") |
| S9-02 | 카메라 잠김 | 있음 | 같음(2차: 계정 칸이 없어 [지금 다시 조사] · [배치만] 을 첫 줄 끝으로 — 캔버스 한 줄) | — | "카메라 잠김" · "풀림 예상 HH:mm" · [지금 다시 조사] · [배치만] | bb · bl · rect | 줄은 lock-simple(캔버스 자물쇠), 상태 칸은 x-circle-fill + "잠김"(캔버스 '✕ 잠김', 3차) | "카메라 잠김" | 고침 | 이전 없음. HTTP 423 · Locked · `locked_until` |
| S9-03 | 프로파일 사다리 머리 · 세션 n/3 | 있음 | 같음 | — | 같음 | 세션 3 이상 evt, 아니면 tx2 | — | 있음 | 고침 | |
| S9-03 | 사다리 카드 3장 | 있음 | 같음 | — | 역할 · 해상도(고정폭 13 500) · 코덱 fps | 켬 bg · ln3 / 끔 ln | — | — | 고침 | 3단계 카드가 서버 준비 중이었음 → 실제 선택(안 쓰면 "안 씀 · 세션 1개 절약") |
| S9-03 | 프로파일 표 · 라디오 · 자동 칩 · 3단계 안 씀 | 있음 | 같음 | 열 130·70·100·50·130·100·1fr×3 · 행 38(캔버스 38px, 2차) | 고정폭 값, 비트레이트 "6,144 kbps VBR"(`rate_control`, 3차) | 쓰는 행 sel · GOP 주의 evt · MJPEG tx4 | 라디오(직접 그림) + "자동" 칩, GOP 주의 triangle-fill | — | 고침 | 이전 체크 ✓ 글리프 · 3단계 칸 "—". 2차: [3단계 안 씀] 라디오 표시가 어두운 바탕에 묻혀 안 보이던 것 → 표 라디오와 같은 모양(ln3 · bg / ac 점), 글 tx2. MJPEG 행은 녹화~3단계 3칸 합침. 등록 본문 `ladder`(R20.1) |
| S9-04 | 권고 GOP | 있음 | 같음 | — | todo "60 (3초) → 20 (1초)" / applied "20 (1초) 적용됨" / kept "60 (3초) 그대로"(3차: 캔버스 글) | todo wb · wl / applied okb · ok · okt / kept ln2 | triangle-fill / check-circle-fill / circle | 있음 | 고침(3차) | [그대로 두기] · [카메라에 적용] 모두 [되돌리기] 로 |
| S9-04 | GOP [카메라에 적용] | 있음 | 같음 | 작게 24 | 같음(요청 중 "적용 중…") | 주 | 켜짐. 서버가 404 면 그때 비활성 + "서버 준비 중 — POST /api/v1/discovery/encoder" | — | 고침(3차) | `POST /discovery/encoder {접속, profile, gov = fps}` → 표 GOP 가 바뀌고 초록 카드. [되돌리기] 는 원래 gov 로 다시 보낸다 |
| S9-04 | 권고 시각 · [NTP 를 서버 <주소> 으로] | 있음 | 같음 | 작게 24 | todo "+2.4초 · NTP 없음/어긋남/확인" / set "NTP 10.0.0.10 · 오차 0.1초" · 버튼 주소 = 카메라에 닿는 서버 NIC 주소(없으면 접속한 서버) | todo wb · wl / set okb · ok · okt | triangle-fill / check-circle-fill | 있음 | 고침(3차) | `POST /discovery/ntp {접속, ntp_server}` → 초록 카드(버튼 없음 — 캔버스) |
| S9-04 | 권고 없음 | 있음 | 같음 | — | "권고 없음" · "인증 뒤 표시" · "조사 전" | ln2 · tx3 | — | — | 고침 | 카드 모양 |
| S9-05 | 기능 요약 | 있음 | 같음 | — | "없음 · 디지털만"(ptz.digital) · "입력 1 · 출력 1 · 녹음 잠금"(audio.outputs) · "✓ 백필 가능 · SD 256GB"(recording.storage_gb) · "사람 · 차량 분류"(metadata.classes) · 진행 중인 단계 값 "조사 중"(tx3) | tx3 / tx · 백필 okt | 백필 = check-circle-fill + 글 | 있음 | 고침(3차) | 진행 폴링마다 다시 만들지 않는다(값이 바뀔 때만 — 깜박임 · 빈 칸 문제 고침) |
| S9-06 | 조사 원본 JSON | 있음 | 같음 | — | 같음 | ac 밑줄 | — | 있음 | 고침(3차) | 재조사했으면 "재조사 전" · "지금" 을 나란히(설계 '재조사 전후 비교'), 처음이면 하나 |
| S9-back · S9-next | 이전 · 다음: 지역 · 그룹 | 있음 | 같음 | 28 | 같음 + 메모 "인증 안 된 n대는 배치만 진행" | 보조 · 주 | 비활성 + 툴팁(권한: camera.manage 필요 · 조사 끝난 카메라가 없음) | — | 고침 | [이전] 고스트 → 보조(캔버스 `.b`), 조사가 끝난 카메라가 하나라도 있으면 넘어간다(조사 중인 것은 배치만) |

## 3. 화면 상태 대조표

| 상태(캔버스 '상태 보기') | 클라이언트에서 띄운 방법 | 같음/다름 | 판정 | 메모 · 이미지 |
|---|---|---|---|---|
| S8 결과 | 가짜 서버 scan done(10대) + 직접 입력 3대 | 같음(글 · 수는 데이터) | 고침 | Discovery-result-before/after.png |
| S8 검색 중 | scan 이 running + 지금까지 응답한 4대 | 같음 | 고침 | Discovery-scan-*.png — [중지] · 진행 막대 · 응답한 4대가 표에 쌓임 · "수집 중 · 4" · "응답 기다리는 중…" · [다음] 잠김 · "선택 0대"(고른 것은 남았다가 끝나면 다시 셈) |
| S8 0대(빈 상태) | devices [] | 같음 | 고침 | Discovery-empty-*.png. [IP 범위로 검색] · [직접 입력] 은 방식을 바꾸고 결과 보기(빈 표)로 — DCLogic view='result'(2차) |
| S8 오류(다시 검색 실패) | 결과가 있는 뒤 scan 500 | 직전 결과를 흐리게(표 잠금 · 툴팁) + 상태 "검색하지 못했습니다 · <원인> · 직전 결과" + [다시 검색] | 고침(2차) | 시험 RescanErrorKeepsDimmedPreviousResults — 공통 규칙 '오류: 직전 데이터 흐리게 + 원인 + 다시 시도' |
| S8 망 다름 | NIC 목록 + 카메라 대역 192.168.10.0/24, 응답 0 | 같음 | 고침(3차) | Discovery-net-after.png — 상태 "⚠ 응답 0 · 망 다름" · 망 다름 줄 · 빈 상태 "이 대역에서 응답 없음" |
| S8 불러오는 중 | 처음 열 때 자동 검색 중 | 검색 중과 같은 표 + 대기 줄 | 같음 | |
| S8 오류 · 권한 없음 · 서버 준비 중 | scan 500 · 403 · 404 | ScreenState 카드(서버 준비 중은 엔드포인트를 `?` 에) | 같음 | 시험 ScanServerPendingAndNoPermission |
| S9 인증 실패(기본) | c 카메라 401 두 번(자동 재시도 1회), d 진행 작업 '… 9/10' | 같음 | 고침(3차) | Probe-fail-*.png — 머리 "4대 중 2대 완료 · 1대 진행 중 · 1대 인증 실패", 칩 "401 · 2회", 2단계 아래 '401' |
| S9 진행 중 | 계정 다시 넣고 [다시 조사] → c 진행 작업 '… 4/10'(1~3 ✓ · 9 · 48 · 66) | 같음 | 고침(3차) | Probe-ok-*.png — 머리 "2대 완료 · 2대 진행 중", 상태 칸 글을 조건 대기로 단언 |
| S9 잠금 | c 카메라 HTTP 423 + locked_until, d 진행 중 | 같음 | 고침(3차) | Probe-locked-*.png — 머리 "4대 중 2대 완료 · 1대 진행 중 · 1대 잠김", 상태 칸 '✕ 잠김' · 2단계 아래 '423' |
| S9 오류 · 서버 준비 중 · 권한 없음 | probe 500 · 404 · 403 | 오류 줄(원인 + [다시 조사]) · 상태 카드 | 고침(3차) | 시험 ProbeRequestErrorsShowCauseAndRetry |
| 권한 없음(버튼) | Deps.allowed | 비활성 + "권한: camera.discover/camera.manage 필요" | 고침 | 시험 PermissionsDisableWithTooltip |
| 서버 전환 중 · 저장 실패 | — | 이 화면은 저장 화면이 아님(등록 실패는 상태 칸 "등록 실패" + 툴팁 원인, [다음] 다시 켜짐) | 같음 | 시험 PlaceOnlyAndRegisterFailure |

## 4. 핸들러 대조표(DCLogic → 클라이언트)

| 보드 | 핸들러 | 캔버스 상태 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|
| Discovery | `views[].pick` | 미리보기 보기 바꿈 | 캔버스 전용 | 해당 없음 | — |
| Discovery | `modes[].pick` | mode = ws · range · manual | `setMode` — 입력 칸 보임 · 포커스, 검색 중이면 멈춤 | 예 | ManualProbe · RangeProbesEachAddress |
| Discovery | `startScan` | view = scan(행 4대 · selCount 0) | `startSearch` — running · 진행 막대 · [중지], 폴링마다 응답한 줄을 표에 쌓음 · 선택 0대 | 예 | ScanningShowsStopProgressAndStops · ScanCollectsRowsWhileRunningAndLocksNext · DiscoveryFidelity.S8Scanning |
| Discovery | `stopScan` | view = result | `stopSearch` — "중지 · 결과 n" | 예 | ScanningShowsStopProgressAndStops |
| Discovery | `useEth2` | view = scan | 망 다름 줄 [eth2 로 다시 검색] → `setNic(suggest)` + `startSearch`(본문 nic) | 예(3차) | NicListAndNetMismatch · DiscoveryFidelity.S8NetMismatch |
| Discovery | `toRange` | mode = range, view = result | 빈 상태 · 망 다름 줄 [IP 범위로 검색] → `setMode(Range)` + 결과 보기(빈 표, 망 다름 줄 닫힘) | 예 | EmptyScanOffersRange(빈 카드 숨김 · 표 보임 · "0 표시") · NicListAndNetMismatch |
| Discovery | `toManual` | mode = manual, view = result | 빈 상태 [직접 입력] → `setMode(Manual)` + 결과 보기(빈 표) | 예 | EmptyScanOffersRange(빈 카드 숨김 · 표 보임) |
| Discovery | `toggleHide` | hide = !hide | 등록됨 숨기기 → 표 · 머리 글 | 예 | AutoScanPollsAndHidesRegistered · EmptyWhenOnlyRegisteredShowsThem |
| Discovery | `toggleAll` | 고를 수 있는 것 모두 켬/끔 | 머리 첫 칸 체크 상자 | 예 | AutoScanPollsAndHidesRegistered |
| Discovery | `rows[].toggle` | sel[id] 반전 · 행 sel 바탕 | 체크 칸(어디를 눌러도) · `setSelected` · 행 바탕 | 예 | AutoScanPollsAndHidesRegistered |
| Discovery | `toggleBasic` | basic 반전 · 스위치 · 경고 글 | `Switch` → 글 · tone · 아이콘, 등록 본문 allow_basic_auth | 예 | BasicSwitchWarnsAndRegistersAllowBasic |
| Discovery | (링크) 다음 / 취소 / 닫기 | Probe / Main | `goProbe` / `closeRequested` | 예 | ProbeAuthRetryPickAndRegister · DiscoveryInstall |
| Probe | `views[].pick` | auth = ok · fail · locked | 캔버스 전용(실제 상태는 조사 결과) | 해당 없음 | — |
| Probe | `rows[].pick` | cam = id | 표 행 클릭 → currentRowChanged → `setCurrentTarget` | 예 | ProbeAuthRetryPickAndRegister(표 칸을 마우스로 눌러 사다리 · 권고 카메라가 바뀜) |
| Probe | `retry` | auth = ok(다시 조사 중) | [다시 조사] · [지금 다시 조사] → `reprobe`(새 계정) | 예 | ProbeAuthRetryPickAndRegister · LockedCameraShowsUnlockTimeAndRetryNow(뒤 결과 "완료" · 줄 사라짐) · DiscoveryFidelity.S9Views |
| Probe | (표시) 상태 칸 · 권고 글 | "✓ 완료 · 0.7초" · "… 4/10" · "+2.4초 · NTP 없음" | 단계 ms 합 · Running 단계 수 · `ntpState` | 예 | ProbeStatusTotalSecondsNtpAndName · ProgressNtpDisplayNameAndDefaultPassword |
| Probe | [배치만](핸들러 없음) | — | `place_only` → 상태 "배치만", 접속 정보만 등록 | 예 | PlaceOnlyAndRegisterFailure |
| Probe | `pickRec` · `pickLive` · `pickThird` | pick[cam][역할] = token · 세션 n | `pickProfile` · `pickThird` · 카드 · 세션 | 예 | ProbeAuthRetryPickAndRegister · LadderPicksThirdNoneAndSessions |
| Probe | `pickThirdNone` | third = none | [3단계 안 씀] → "안 씀 · 세션 1개 절약" · 세션 n−1 · 표 라디오 꺼짐 · 등록 ladder | 예 | LadderPicksThirdNoneAndSessions |
| Probe | `applyGop` | gop = applied | POST /discovery/encoder → 초록 카드 "20 (1초) 적용됨" · 표 GOP · [되돌리기](원래 gov 로 다시) | 예(3차) | GopApplyUndoAndNtpSet |
| Probe | `keepGop` | gop = kept | kept 카드 + [되돌리기] | 예 | ProbeAuthRetryPickAndRegister |
| Probe | `resetGop` | gop = todo | todo 카드(적용했으면 카메라 값도 되돌림) | 예 | ProbeAuthRetryPickAndRegister · GopApplyUndoAndNtpSet |
| Probe | `setNtp` | ntp = set | POST /discovery/ntp → 초록 카드 "NTP <주소> · 오차 0.1초" | 예(3차) | GopApplyUndoAndNtpSet |
| Probe | (링크) 이전 / 다음 | Discovery / RegionGroup | `goSearch` / `registerAll` → settings.open region_group | 예 | PlaceOnlyAndRegisterFailure · ProbeAuthRetryPickAndRegister |

위험 동작: 이 화면에는 설계 문서의 위험 동작(되돌릴 수 없거나 범위가 큰 동작)이 없다. Basic 허용은 등록 전 선택이라 경고 글 ·
감사(서버)로 다루고 2차 확인은 두지 않는다(캔버스와 같다). 되돌리기는 권고 [그대로 두기] ↔ [되돌리기] 로 한다.

## 5. 남긴 차이와 이유

3차에서 서버에 아직 없는 기능도 계약(아래 '서버 요청')대로 클라이언트를 만들고 가짜 서버로 시험했다. 그래서 이 표에는 서버가 실제로
주기 전까지 실서버에서 안 보이는 것과, 캔버스 · 데이터 · 공용 부품 때문에 남는 것만 둔다.

| 요소 ID | 차이 | 이유 |
|---|---|---|
| S8-03 · S9-01 · S9-04 · S8-05 · S9-05 | 실서버에서는 NIC 고르기 · 망 다름 · 단계 ms · GOP/NTP 적용 · basic_only · 기본 비밀번호 의심 · 제조사/MAC · VBR · SD 용량 · 디지털 PTZ · 오디오 출력 · 분석 분류가 서버가 그 값을 줄 때부터 보인다 | 서버 기능 — 클라이언트 구현 · 시험 끝(가짜 서버). 서버 요청: `GET /api/v1/system/nics {node, nics:[{name,cidr,address}], camera_subnets}` · scan 본문 `nic` · `POST /discovery/probe` 결과의 steps[].status · ms(동기 — 진행 작업 계약은 두지 않음, 총괄 결정 ②) · `POST /discovery/encoder {접속, profile, gov}` · `POST /discovery/ntp {접속, ntp_server}` → `{offset_ms}` · 조사 결과 `basic_only` · `default_password` · scan `vendor`/`mac` · media_profiles[].`rate_control` · capabilities `ptz.digital` · `audio.outputs` · `recording.storage_gb` · `metadata.classes`. 서버가 404 면 그 버튼 · 칸은 서버 준비 중으로 드러난다 |
| S8-02 | 상태 "응답 10 (신규 8 · 등록됨 2)" vs 캔버스 "응답 23 (신규 17 · 등록됨 6)" · 검색 중 "0.1 / 3.0초 · 응답 4" vs "1.8 / 3.0초 · 응답 9" | 데이터 — 캔버스 숫자는 같은 보드의 표(11줄)와도 맞지 않는다. 클라이언트는 실제 응답 수를 센다 |
| S8-cancel · S8-next | 잠긴 [다음: 기능 조사] 가 회색(캔버스는 주 버튼 45%) | 공용 부품 — 버튼 비활성 모양은 ui/kit 버튼 QSS(공용 요청) |
| S9 | 바닥 줄 고정 | 캔버스는 보드가 길어져 [다음] 이 900 밖으로 나간다 — 앱은 본문만 굴리고 바닥 줄은 늘 보인다(의도) |
| 공통 | 비밀번호 점 크기 · 글꼴 굵기 · 앱 이름 "Open NVR"(캔버스 "NVR Client") | 공용 부품 — 입력 · 글꼴 · AppBar 제목은 앱 QSS · 번들 글꼴 · AppBar(offscreen 대조는 시스템 글꼴) |
| 머리 | 상태 미리보기 | 캔버스 전용 |

## 6. 전후 이미지
- img/discovery/Discovery-result-before.png · -after.png
- img/discovery/Discovery-scan-before.png · -after.png
- img/discovery/Discovery-empty-before.png · -after.png
- img/discovery/Discovery-net-after.png(3차 — 이전엔 상태가 없었다)
- img/discovery/Probe-fail-before.png · -after.png
- img/discovery/Probe-ok-before.png · -after.png
- img/discovery/Probe-locked-before.png · -after.png

## 7. 다룬 SB 흐름 · 시나리오
- SB1(최초 설치 → 카메라 등록, S8 · S9 컷) — apps/nvr-client/e2e/scenarios/s8-sb1-camera-add.json(새로 씀, 돌리지 않음 — 데모 서버에 카메라
  하나를 등록한다)
- apps/nvr-client/e2e/scenarios/s8-discovery.json · s9-probe.json — Basic 스위치 · 3단계 안 씀 · 새 요소 ID 로 고침(돌리지 않음).
  2차: s8-discovery 에 [다시 검색] 중 [중지] · 선택 0대 · [다음] 잠김 · 수집 중 글, s9-probe 에 시각 권고 글 · [NTP 를 서버 …] 상태
- 단위 시험(offscreen): `ctest -R "^Discovery"` 42개 통과(로직 12 · 마법사 25 · 대조 5).

## 8. 2차 대조(재부팅 뒤 이어서)
- 고친 것: 검색 중 줄 쌓기 · 선택 0대, 다시 검색 오류 = 직전 결과 흐리게, 빈 상태 → 결과 보기, 상태 덩어리 오른쪽 정렬, 기본 비밀번호 의심,
  S9 이름 규칙(같은 기종만 위치로) · 진행 중 단계 · 완료 초, 인증 · 잠김 줄 배치, 프로파일 행 38, [3단계 안 씀] 라디오 모양, GOP · NTP 권고 글,
  숨는 위젯의 포커스 옮기기(포커스 링이 엉뚱한 곳에 뜨지 않게), 굴림 틀 NoFocus.
- 이미지: -after.png 6장을 2차 결과로 바꿨다(왼쪽 캔버스 · 오른쪽 클라이언트).

## 9. 3차 대조(독립 검토 지적 반영)
- 핸들러: `useEth2`(NIC 목록 · 망 다름 · eth2 로 다시 검색) · `applyGop`(초록 카드 · 표 GOP · 되돌리기는 카메라 값도) · `setNtp`(초록 카드)를
  계약대로 구현 — 남은 핸들러 없음(`views[].pick` 은 캔버스 미리보기 전용).
- S9-01: 실패 칸 아래 HTTP 코드('401' · '423'), 상태 칸 '✕ 잠김', 조사 진행 작업 폴링 → "… n/10"(진행 중인 단계 번호) · 단계별 ✓ · ms,
  조사 요청 실패(500 · 404 · 403) = 상태 칸 원인 툴팁 · 오류 줄 · 서버 준비 중/권한 없음 카드, basic_only 카메라별 허용.
- S9-02: 401 은 한 번 더 자동으로 묻고 2회째에 멈춘다(칩 "401 · 2회 · 재시도 멈춤"). S9-03 "6,144 kbps VBR". S9-05 디지털 PTZ ·
  오디오 출력 · SD 용량 · 분석 분류 · 진행 중 값 "조사 중"(폴링마다 다시 만들지 않게 고침 — 진행 중 화면에서 기능 요약이 비던 문제).
  S9-06 재조사 전후 나란히.
- S8: 등록됨 숨기기 · 전체 선택 체크 상자를 표 체크와 같은 모양으로, 빈 상태 아이콘 '돋보기 −', 빈 상태 글 "서버 NODE-A · eth1 … · 3.0초".
- 대조 하네스: AppBar 설정 탭, S9 는 S9 캔버스 데이터(주차 · DS-2CD2387 · Hikvision 1단계 9ms), Axis · Hikvision 진행 작업으로 세 상태를
  캔버스와 같게 재현, 상태마다 머리 요약 · 상태 칸 글을 조건 대기로 단언, S8 0대 · 망 다름에 공통 계정.
- 시험 보강: EmptyScanOffersRange(결과 보기 전환) · 표 행 마우스 클릭 → 현재 카메라 · LadderPicksThirdNoneAndSessions · GopApplyUndoAndNtpSet ·
  ProbeProgressPollsAndShowsRunningStep · ProbeRequestErrorsShowCauseAndRetry · BasicOnlyNeedsPerCameraAllow · NicListAndNetMismatch ·
  RawJsonComparesBeforeAndAfterReprobe · DefaultPasswordNoteInTable, 잠김 뒤 [지금 다시 조사] 결과 단언.
