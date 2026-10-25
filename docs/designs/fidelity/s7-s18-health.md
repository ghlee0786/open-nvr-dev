# S7 스트림 진단 · 지연 측정 / S18 시스템 상태 — 대조 기록

## 1. 기준
- 보드: `Diagnostics.dc.html`(S7 스트림 진단(단계 플래그)) · `Health.dc.html`(S18 시스템 상태 · 녹화 무결성) · 캔버스 1440×900 · 배율 1
- 문서: 설계 문서 "S7 스트림 진단 · 지연 측정" · "S18 시스템 상태" · 공통 규칙(화면 상태 · 권한 · 위험 동작 · 색과 의미) · 디자인 시스템 3절(의미 색 · 모양 짝) · 4절(글자) · 7절(아이콘)
- 클라이언트: `apps/nvr-client/src/screens/health`(S7 · S18 모두 이 폴더), 브랜치 `cs/s7-s18-health`
- 그림: `tests/screens_health/health_fidelity_test.cpp` — offscreen(`QT_QPA_PLATFORM=offscreen`, `QT_QPA_FONTDIR=C:/Windows/Fonts`)에서 AppBar(72) + 화면을 캔버스와 같은 가짜 데이터로 1440×900 에 띄워 `NVR_TEST_GRAB_DIR` 에 PNG 를 남긴다. 비교는 `scripts/e2e-compare.ps1 -Board S7|S18 -Client <png>`.
  - 글꼴 디렉터리를 주지 않으면 offscreen 에서 한글이 네모로 나온다(`QT_QPA_FONTDIR`).

## 2. 요소 대조표

판정: 같음 · 고침(이번에 맞춤) · 남김(4절에 이유).

### S7 스트림 진단

| 요소 ID | 이름 | 있음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S7 머리 | 제목 · ? · 카메라 · 채널 · 보기 · 갱신 · 로그 내보내기 | 있음 | 같음 | 48 | 같음 | tb · ln | — | 있음 | 고침 | 채널 · 보기를 캔버스 `.seg` 틀(bg · ln2 · 켜짐 acb/act/600)로 묶음, 갱신 시각 고정폭. 로그 내보내기는 받은 진단 JSON 을 파일로 저장(켜짐) |
| S7-01 | 카메라 · 채널 | 있음 | 같음 | 260–340 | 이름 · 주소 · 모델(있는 것만) | — | — | (머리) | 고침 | 콤보 글 "이름 · host · 제조사 모델" |
| S7-01 닫힘 | 라이브 채널 닫힘 카드 | 있음 | 가운데 카드 420 | 같음 | "라이브 채널 닫힘" · "시청자 0명 · 마지막 연결 HH:MM:SS" · [시험 연결 열기] | pn · ln | ○(circle) + 글자 | 있음 | 고침 | 시험 연결은 서버 준비 중(비활성 + 툴팁) |
| S7-02 | 현재 상태 6지표 | 있음 | 같음 | 6열 | 같음 | okt · evt · tx4 | ✓ STREAMING · ▲ 시각 동기 = SVG 아이콘 + 글자 | 있음 | 고침 | 글리프(✓ ▲)를 아이콘으로. 비트레이트 설명 "상한 4.096 · VBR" = 서버 `stats.bitrate_limit_kbps · rate_control`, 없으면 녹화 채널은 카메라 `media_profiles[0].bitrate_kbps`(방식 없음), 둘 다 없으면 "상한 · 방식은 서버 준비 중". 녹화 큐는 서버 준비 중, 손실은 개수(%는 서버가 주지 않음) |
| S7-03 | 단계 워터폴 | 있음 | 2열 | 행 24 · 막대 12 · 이름 140(고정폭) | "#1 최초 연결 · 서버 시작 · 캐시 없음" / "#12 빠른 재연결 · 캐시 사용", 단계 이름 + 짧은 detail("DESCRIBE → 401" · "SETUP video") | lane · ln3 점선 · rec | 생략 = 점선 "생략", 실패 = rec 막대 + ✕ 아이콘 | 있음 | 고침 | 일반 경로는 첫 I-frame 까지 간 마지막 시도(이전엔 실패한 #11 을 그렸다). 인증 방식은 괄호 "AUTH (Digest)" · "AUTH (선제 인증)"(캔버스) |
| S7-04 | 권고 | 있음 | 같음 | 띠 | "▲ 권고 GOP 2.0초 → **1.0초** GovLength 40 → 20 ?" [카메라에 적용] | wb · wl · evt | ▲ 아이콘 + "권고" | 있음 | 고침 | 확인 줄 "스트림 재시작 · 녹화 공백 약 1초 [취소] [적용]". [적용] = closeApply — 줄을 닫고 "ⓘ 보내지 않음 · 카메라 설정 쓰기는 서버 준비 중(2단계)"(카메라에 쓰는 요청 없음). GOP 측정이 없으면 "GOP 측정은 서버 준비 중" + 버튼 꺼짐 |
| S7-05 | 시도 기록 | 있음 | 같음 | 표 | 머리 "시도 기록 · 최근 n회 · ? · [전체 / 실패 · 끊김]", 끝줄 "#9 끊김 → 녹화 공백 8.2초 [녹화 무결성 보기]" | okt · rect · evt | 결과 칸 = 아이콘(check-circle · x-circle · triangle) + 글자 | 있음 | 고침 | 공백 시간 = 끊긴 때 → 다음 시도의 첫 I-frame(다시 붙지 않았으면 "이어지는 중"). 머리 "최근 50회"(서버 보관 범위, 받은 수는 툴팁). OPTIONS 전에 실패한 재시도의 경로 = 앞에 STREAMING 까지 간 시도가 있으면 "빠른 재연결", 없으면 "재연결". 끊김 줄은 경로 · 첫 I-frame "—"(연결 시도가 아니라 끊긴 사건) · 정렬 표시 없음 |
| S7-06 | 프레임 지연 | 있음 | 같음 | 카드 4 · 표 6열 · 분포 카드 | "프레임 지연 ? [측정 프레임 n] [1분 / 10분 / 1시간] 측정 초기화" · 표 구간 · p50 · p95 · p99 · 목표 · 판정 | rs(합계 줄) | 판정 = 아이콘 + 글자 | 있음 | 고침 | 창 · 초기화 동작. p95 칸 · 분포 막대 · 시스템 추가 지연 · 라이브 시작은 남김(4절) |

### S18 시스템 상태

| 요소 ID | 이름 | 있음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시 | `?` | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S18 머리 | 제목 · ? · 문제 n건 · 갱신 · 진단 패키지 | 있음 | 같음 | 48 | 같음 | tb | 배지(triangle/x-circle + "문제 n건") | 있음 | 고침 | 진단 패키지 툴팁의 엔드포인트를 계약(`POST /system/diagnostics`)으로 고침. "예시 상태 [현재 / 암호 ERROR / 서버 끊김]" 구획(`.seg`) + 예시일 때 "예시 — 실제 상태 아님"(evt) |
| 서버 끊김 띠 | 서버 응답 없음 | 있음 | 머리 아래 전체 폭 | 띠 | "▲ 서버 응답 없음 n초 · 아래는 HH:MM:SS 값 · 다시 연결 중 ?" [다시 시도] | wb · wl | ▲ 아이콘 + 글자 | 있음 | 고침 | 본문을 55% 로 흐리게(공통 규칙 — 직전 값 흐리게 유지), 갱신 자리 "마지막 HH:MM:SS" |
| S18-07 | 암호 모듈 ERROR 복구 | 있음 | 머리 아래 카드 | 2px rec 테두리 | "✕ 암호 모듈 ERROR · 이 노드 녹화 중지 n · m대 · HH:MM:SS 부터 ?" + 단계 카드 1 · 2 · 3 | bb · rec · rect | x-circle 아이콘 + 글자 | 있음 | 고침 | ① [재초기화 실행] → 사유 · 비밀번호(재인증) → `POST /system/crypto/reinit` → 실패 "✕ 실패 · 원인 · 시각 · 감사 기록됨 [다시 실행]" ② "✓ B Standby 정상 · 예상 공백 약 0.8~1.5초"(`GET /cluster/status` + 카메라 빠른 재연결 실측) [전환 확인으로] → 이중화(S14) ③ "n초 남음". m대 = 녹화하던 카메라(무결성 24시간 기록이 있는 줄) |
| 시계 띠 | 카메라 시계 어긋남 n대 | 있음 | 본문 맨 위 | 띠 | "▲ 카메라 시계 어긋남 2대 · 이름 오차 … · 녹화 시각은 서버 시계 기준 · 시각 맞춤 권고 [시각 오차 보기]" | wb · wl | ▲ | — | 고침 | 1분 넘게 2초 넘게 어긋난 카메라만. 암호 ERROR 일 때는 숨김(캔버스와 같음) |
| S18-02 | 상태 카드 6 | 있음 | 같음 | 값 17/600 | 이름 + 링크(무결성 · 진단 · 저장소 · 저장소 · 키 · 이중화) · 아이콘 + 값 · 설명 | okt · evt · rect, bad = 2px bl 테두리 | 아이콘 + 값 | (화면 ?) | 고침 | 녹화 = 닫힌 세그먼트 기준(무결성), 카메라 연결 = 카메라별 진단(연결 수 · 재연결 평균 · 오늘 끊김), 이중화 = `GET /cluster/status`(cluster.manage) "A Active · B Standby" · "복제 지연 0.2초 · 증인 정상"(권한 없으면 이 노드 역할 + "상대 노드는 cluster.manage 필요"). 암호 ERROR 일 때 녹화 "0 / n · 암호 모듈 ERROR · 2분 14초" · 연결 "연결은 유지 · 저장 안 됨" · 이중화 "B 승격 가능 · 증인 정상"(캔버스). 라이선스는 남김 |
| S18-01 | 녹화 무결성 | 있음 | 왼쪽 큰 카드 | 칸 20 | 머리 "녹화 무결성 · 최근 24시간 · 칸 = 1시간 · ? · 범례", 끝줄 "정상 n대 접힘 [모두 보기] … 스트림 진단" | lane · bb/bl/rec · wb/wl | ✕ = x-circle 아이콘, ? = question 아이콘, – = 점선 | 있음 | 고침 | `untrusted` 구간 = ? 칸(새), 진행 중 공백을 먼저 정렬, 칸 툴팁. 암호 ERROR 면 녹화하던 카메라의 지금 칸 = 진행 중 공백(색인은 세그먼트가 닫혀야 알기 때문에 화면이 먼저 그림). "스케줄 외"는 남김 |
| S18-04 | 시각 오차 | 있음 | 오른쪽 맨 위 | 표 3열 | 서버 시계 · NTP 출처 · 오차 · 동기/시각 미동기, 카메라 오차 · 시각 맞춤 권고 / 지켜보는 중 n초, 나머지 n대 | okt · evt · tx4 | 아이콘 + 글자(◆ 미동기 = diamond) | 있음 | 고침 | 서버 준비 중 카드였던 것을 health `clock` + 카메라별 `clock_skew_ms` 로 채움. [일괄 NTP 적용…] → 확인 줄(대상 이름 · 사유 · 대상 수 입력 2차 확인) |
| S18-05 | 암호 모듈 | 있음 | 오른쪽 | 카드 | 이 노드(아이콘 + 상태) · 상대 노드 · 자가시험 · KEK + 링크 "저장소 · 키" | okt · tx4 | 아이콘 + 글자 | 있음 | 고침 | 상대 노드 · 자가시험 · KEK 는 남김 |
| S18-03 | 디스크 | 있음 | 오른쪽 | 카드 | 서버 준비 중 | — | — | 있음 | 남김 | 서버 계약 없음 |
| S18-06 | 이 클라이언트 | 있음 | 오른쪽 아래 | 카드 | 디코더 HW/SW · GPU · 렌더 · 자동 조치(아이콘 + 글자) | okt · evt | 아이콘 + 글자 | 있음 | 고침 | |

## 3. 화면 상태 대조표

| 상태 | 클라이언트에서 띄운 방법 | 판정 | 메모 · 이미지 |
|---|---|---|---|
| 불러오는 중 | 첫 응답 전(S7-state · S18-02-state · S18-01-state · S18-04-state = loading) | 같음 | ScreenState 회색 자리 |
| 빈 상태 | 카메라 0대(S7 · S18-01 "등록된 카메라가 없습니다" + 다음 행동), 지연 = 이 카메라를 보고 있지 않음 | 같음 | img/health/Diagnostics-latency-after.png |
| 오류 | S18 서버 응답 없음 → 띠 + 직전 값 흐리게 + [다시 시도](예시 "서버 끊김"도 같은 띠, [다시 시도]는 꺼짐), S7 은 ScreenState 오류 + 다시 시도 | 고침 | img/health/Health-stale-after.png |
| 권한 없음 | S7 403 → 권한 안내(camera.manage). 버튼: [카메라에 적용](camera.manage) · [재초기화 실행](system.config) · [일괄 NTP 적용…] · 확인 줄 [적용](camera.manage) 비활성 + "권한: … 필요". 이중화 카드는 cluster.manage 없으면 이 노드 역할 + 이유 | 고침 | 단위 시험 DiagnosticsAdviceConfirmStep · HealthCryptoReinitFlow · HealthClockSkewAndNtpConfirm · HealthPreviewAndCluster |
| 서버 준비 중 | 녹화 큐 · GOP 측정 · 인코더 쓰기 · 시험 연결 · 디스크 · 라이선스 · 진단 패키지 · 일괄 NTP 적용 | 같음 | 엔드포인트는 ? · 툴팁에 |
| 서버 전환 중 | 서버 끊김 띠와 같은 경로(재시도 1 · 2 · 4 · 8초, 값 유지) | 같음 | |
| 암호 ERROR(캔버스 예시 상태) | health `kcrypto_state=ERROR`, 또는 예시 [암호 ERROR](v.pick) | 고침 | img/health/Health-crypto-after.png |

## 4. DCLogic 핸들러 대조(구현 여부)

| 보드 | 핸들러 | 버튼 | 캔버스 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|---|
| S7 | chRec · chLive | 녹화 · 메인 / 라이브 · 서브 | ch → 라이브면 닫힘 카드 | `setChannel` — 라이브가 idle 이면 닫힘 카드(서버 상태로 판정) | 됨 | DiagnosticsShowsStatsAndAttempts |
| S7 | tabConn · tabLat | 연결 / 지연 | tab → 보기 | `setView` | 됨 | 같음 · DiagnosticsLatencyReadsOpenTile |
| S7 | openApply | 카메라에 적용 | apply=true → 확인 줄 | `setApplyOpen(true)` — 권고가 있고 권한이 있을 때만 | 됨 | DiagnosticsAdviceConfirmStep |
| S7 | closeApply(취소) | 취소 | apply=false | `setApplyOpen(false)` | 됨 | 같음 |
| S7 | closeApply(적용) | 적용 | apply=false | `runApply` — 줄을 닫고 권고 띠에 "보내지 않음 · 카메라 설정 쓰기는 서버 준비 중(2단계)"(인코더 쓰기 REST 가 생기면 그 요청으로) | 됨(전환) · 보내기는 서버 준비 중 | DiagnosticsAdviceConfirmStep |
| S7 | fAll · fBad | 전체 / 실패 · 끊김 | filter | `setBadOnly` | 됨 | DiagnosticsShowsStatsAndAttempts |
| S7 | w.pick | 1분 · 10분 · 1시간 | win → 값 | `setWindow` — 1초 표본을 창 안에서 모음 | 됨 | DiagnosticsLatencyReadsOpenTile · LatencyWindowAggregates |
| S7 | (핸들러 없음) | 측정 초기화 · 로그 내보내기 · 녹화 무결성 보기 · 시험 연결 열기 | — | `resetLatency` · `exportLog` · system.health 의도 · 비활성 | 됨(시험 연결 = 서버 준비 중) | DiagnosticsExportsLog 등 |
| S18 | v.pick | 예시 상태(현재 · 암호 ERROR · 서버 끊김) | view · reinit=idle | `setPreview` — 띠 · 카드 · 무결성을 그 상태로 그리고 "예시 — 실제 상태 아님", 재초기화 단계는 처음으로, 예시가 만든 띠의 동작(재초기화 · 다시 시도)은 꺼짐. 서버 상태는 바꾸지 않는다. 실제 ERROR · 끊김은 예시와 상관없이 뜬다 | 됨 | HealthPreviewAndCluster |
| S18 | runReinit | 재초기화 실행 · 다시 실행 | reinit idle → fail | `askReinit` → `POST /system/crypto/reinit {password, reason}` → idle · busy · ok · fail | 됨 | HealthCryptoReinitFlow |
| S18 | openNtp | 일괄 NTP 적용… | ntp=true | `setNtpOpen(true)` — 권고 카메라 ≥ 1 · camera.manage | 됨 | HealthClockSkewAndNtpConfirm |
| S18 | closeNtp(취소) | 취소 | ntp=false | `setNtpOpen(false)` | 됨 | 같음 |
| S18 | closeNtp(적용) | 적용 | ntp=false | `runNtp` — 위험 동작: 대상 이름 · 사유 · 대상 수 입력(2차 확인) 뒤에 켜짐 → 줄을 닫고 "보내지 않음 · 카메라 일괄 NTP 는 서버 준비 중(3단계)" | 됨(전환) · 보내기는 서버 준비 중 | HealthClockSkewAndNtpConfirm |
| S18 | (핸들러 없음) | 칸 클릭 · 모두 보기 · 스트림 진단 · 카드 링크 · 시각 오차 보기 · 전환 확인으로 | — | playback.open · setShowAll · camera.diagnose · settings.open · 스크롤 | 됨 | HealthCardsIntegrityAndOffline |
| S7 · S18 | setTheme | AppBar | 테마 | 공용 AppBar · 화면은 themeChanged 에 다시 칠함 | 됨(공용) | — |

## 5. 남긴 차이와 이유

| 요소 ID | 차이 | 이유 |
|---|---|---|
| S7-02 녹화 큐 · fps/GOP | 녹화 큐 "—", GOP 는 서버가 주면 보임 | 서버 기능 — diagnostics `stats` 에 `gop_ms` · `gov_length` · `codec` · 녹화 큐(바이트 · 쓰기 지연)가 없다. 클라이언트는 `gop_ms` · `gov_length` · `codec` 이 오면 쓴다 |
| S7-02 패킷 손실 | "0개"(캔버스 "0.00%") | 서버는 누적 손실 개수만 준다(받은 패킷 수 없음) |
| S7-04 [적용] | 누르면 줄이 닫히고 "보내지 않음"을 남긴다(카메라 GOP 는 그대로) | 서버 기능 2단계 — ONVIF SetVideoEncoderConfiguration REST 가 계약에 아직 없다 |
| S7-01 [시험 연결 열기] | 비활성 | 서버 기능 — 라이브 채널 30초 시험 연결 엔드포인트 없음 |
| S7-06 p95 · 분포 막대 · 시스템 추가 지연 · 라이브 시작 | p95 "—", 분포 = 빈 상태, 두 카드 "—" | 공용 부품 — `video::LivePipeline::latency()` 가 최근 300 프레임의 p50 · p99 만 공개(프레임별 시각 · p95 · 시작 지연 없음). 시스템 추가 지연은 R18 상 서로 다른 시계를 빼지 않는다(수동 glass-to-glass) |
| S7-06 창 값 | p50 = 1초 표본의 중앙값, p99 = 최댓값 | 위와 같은 이유 — 프레임별 시각이 열리면 정확한 창 분위수로 바꾼다 |
| S7 · S18 SectionHeader `?` | 묶음 머리의 `?` 가 줄 오른쪽 끝(캔버스는 제목 바로 옆) | 공용 부품 — `kit::SectionHeader` 가 도움말을 오른쪽 끝에 둔다(fidelity README "제목 줄 오른쪽 끝에 둔다") |
| S18-02 라이선스 · 인증서 | "—" | 서버 기능 — `/system/health` 의 TLS 인증서 남은 날 · 채널 수 필드가 아직 없다 |
| S18-02 저장 | "—" | 서버 기능 — `/system/health` 에 볼륨 사용률이 아직 없다(클라이언트는 오면 쓴다) |
| S18-03 디스크 | 서버 준비 중 | 서버 계약 없음(S.M.A.R.T. 엔드포인트) |
| S18-05 상대 노드 · 자가시험 · KEK | 서버 준비 중 | 서버는 연결한 노드의 `kcrypto_state` 만 준다 |
| S18-01 – 스케줄 외 | "– 녹화 기록 없음"(24시간 기록 0) | 서버 기능 — timeline 에 스케줄 구간이 없다 |
| S18-07 ③ 남은 초 · 중지 경과 | 이 PC 가 ERROR 를 처음 본 때부터 | 서버 기능 — health 에 ERROR 시작 시각이 없다 |
| S18-07 ② 예상 공백 | 캔버스 "2~3초" 대신 R7.6 식(승격 0.3~1초 + 오늘 빠른 재연결 평균~최대). 빠른 재연결 기록이 없으면 "예상 공백은 이중화 화면에서" | 서버 기능 — 전환 예상 공백을 서버가 주지 않는다(`/cluster/status` 에 없음). cluster.manage 가 없으면 상대 노드 상태도 "cluster.manage 필요" |
| S18-02 이중화 상대 노드 | 지금 서버는 `witness_reach` · `lag_ms` · `can_promote` 를 주지 않는다 — 없으면 "증인 …"·"복제 지연"을 빼고, `last_ok_us` 3초 안이면 승격 가능으로 본다 | 서버 기능 — PRD 추가 필드(S14 와 같은 계약) |
| S18 예시(암호 ERROR) 공백 합계 | 고른 직후 "0.0초+"(1초 단위로 늘어남) | 예시가 고른 때를 ERROR 시작으로 본다 |
| 비교 이미지(암호 ERROR · 서버 끊김) | 캔버스 쪽이 "현재"로 그려진다 | 공용 도구 — `e2e-compare.ps1 -State '{"view":"crypto"}'` 가 Health 보드의 view 를 바꾸지 못한다(ntp · apply 는 바뀜) |
| S18 진단 패키지 | 비활성 | 서버 기능 — `POST /system/diagnostics` 없음 |

## 6. 전후 이미지(`img/health/`)
- Diagnostics-base-before.png · Diagnostics-base-after.png — 연결 보기
- Diagnostics-apply-after.png — 권고 확인 줄(openApply) · 비트레이트 "상한 · 방식" · 시도 기록 "최근 50회" · AUTH (Digest)
- Diagnostics-closed-after.png — 라이브 채널 닫힘
- Diagnostics-latency-after.png — 지연 보기(빈 상태 — 이 PC 에 라이브 타일 없음)
- Health-base-before.png · Health-base-after.png — 현재
- Health-ntp-after.png — 일괄 NTP 확인 줄(openNtp)
- Health-crypto-after.png — 예시 [암호 ERROR](v.pick) — 띠 ① ② ③ · 카드 · 무결성 진행 중 공백(캔버스 쪽은 처음 상태로 그려진다 — 5절)
- Health-stale-after.png — 예시 [서버 끊김](v.pick) — 띠 + 흐림

## 7. 다룬 SB 흐름 · 시나리오(헤디드 — 돌리지 않음)
- S7 단독 — `apps/nvr-client/e2e/scenarios/s7-diagnostics.json`(chLive · chRec · fBad · fAll · tabLat · w.pick · 측정 초기화 · tabConn)
- S18 단독 — `apps/nvr-client/e2e/scenarios/s18-health.json`(v.pick 암호 ERROR · 서버 끊김 · 현재 — 각 grab)
- SB11 녹화 공백 감지 → 원인 분리 — `apps/nvr-client/e2e/scenarios/s18-sb11-gap.json`(S18 → [진단] → S7 → 다시 S18). 암호 ERROR 복구는 단위 시험이 덮는다
- SB16 시각 동기 — `apps/nvr-client/e2e/scenarios/s18-sb16-clock.json`(S18-04 → S7-02 시각 동기). 일괄 NTP 확인 줄은 단위 시험이 덮는다

## 8. 시험
- `ctest --test-dir build/check -C Release -R "^Health"` — 23건 통과(HealthLogic 10 · HealthScreensTest 10 · HealthFidelity 2 · HealthInstall 1), `--repeat until-fail:3` 도 통과
