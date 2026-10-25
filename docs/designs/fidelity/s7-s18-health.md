# S7 스트림 진단 · 지연 측정 / S18 시스템 상태 — 대조 기록

## 1. 기준
- 보드: `Diagnostics.dc.html`(S7 스트림 진단(단계 플래그)) · `Health.dc.html`(S18 시스템 상태 · 녹화 무결성) · 캔버스 1440×900 · 배율 1
- 문서: 설계 문서 "S7 스트림 진단 · 지연 측정" · "S18 시스템 상태" · 공통 규칙(화면 상태 · 권한 · 위험 동작 · 색과 의미) · 디자인 시스템 3절(의미 색 · 모양 짝 · "문서 · 캔버스의 기호는 표기법, 앱은 SVG 아이콘") · 4절(글자) · 7절(아이콘)
- 클라이언트: `apps/nvr-client/src/screens/health`(S7 · S18 모두 이 폴더), 브랜치 `cs/s7-s18-health`
- 그림: `tests/screens_health/health_fidelity_test.cpp` — offscreen(`QT_QPA_PLATFORM=offscreen`, `QT_QPA_FONTDIR=C:/Windows/Fonts`)에서 AppBar(72) + 화면을 캔버스와 같은 가짜 데이터로 1440×900 에 띄워 `NVR_TEST_GRAB_DIR` 에 PNG 를 남긴다. 그리기 전에 S18-04 표 줄이 겹치지 않는지(줄마다 글 높이 이상 · 위에서 아래로 차례) 단언한다.
- 비교: `scripts/e2e-compare.ps1 -Board Diagnostics|Health -Client <png> [-State …]`. 캔버스 상태는 PowerShell 에서 따옴표를 이스케이프한 JSON 으로 준다 — 예: `-State '{\"view\":\"crypto\",\"reinit\":\"fail\"}'`(이스케이프하지 않으면 따옴표가 빠져 처음 상태로 그려졌다 — 지난 판의 "캔버스 쪽이 현재로 그려짐"의 원인).
  - 글꼴 디렉터리를 주지 않으면 offscreen 에서 한글이 네모로 나온다(`QT_QPA_FONTDIR`).

## 2. 요소 대조표

판정: 같음 · 고침(이번에 맞춤) · 남김(5절에 이유).

### S7 스트림 진단

| 요소 ID | 이름 | 있음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시(기호+글자) | `?` | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S7 머리 | 제목 · ? · 카메라 · 채널 · 보기 · 갱신 · 로그 내보내기 | 있음 | 같음 | 48 | 같음 | tb · ln | — | 있음 | 고침 | 채널 · 보기를 캔버스 `.seg` 틀로 묶음, 갱신 시각 고정폭. 로그 내보내기는 받은 진단 JSON 을 파일로 저장(켜짐) |
| S7-01 | 카메라 · 채널 | 있음 | 같음 | 260–340 | 이름 · 주소 · 모델(있는 것만) | — | — | (머리) | 고침 | 콤보 글 "이름 · host · 제조사 모델"(대조 가짜 데이터에는 이름만) |
| S7-01 닫힘 | 라이브 채널 닫힘 카드 | 있음 | 가운데 카드 420 | 같음 | "라이브 채널 닫힘" · "시청자 0명 · 마지막 연결 HH:MM:SS" · [시험 연결 열기] | pn · ln | ○(circle) + 글자 | 있음 | 고침 | 시험 연결은 서버 준비 중(비활성 + 툴팁) |
| S7-02 | 현재 상태 6지표 | 있음 | 같음 | 6열 | 같음 | okt · evt · tx4 | ✓ STREAMING · ▲ 시각 동기 = SVG 아이콘 + 글자 | 있음 | 고침 | "STREAMING HH:MM:SS 부터" = 마지막 성공 시도의 **첫 I-frame 시각**(이번에 고침 — 캔버스 #12 14:31:57.812 + 491 ms → "14:31:58 부터"). 비트레이트 설명 "상한 4.096 · VBR" = 서버 `stats.bitrate_limit_kbps · rate_control`, 없으면 카메라 `media_profiles[0].bitrate_kbps`, 둘 다 없으면 "상한 · 방식은 서버 준비 중". 녹화 큐는 서버 준비 중, 손실은 개수 |
| S7-03 | 단계 워터폴 | 있음 | 2열 | 행 24 · 막대 12 · 이름 140(고정폭) | "#1 최초 연결 · 서버 시작 · 캐시 없음" / "#12 빠른 재연결 · 캐시 사용", 단계 이름 + detail("DESCRIBE → 401" · "SETUP video") | lane · ln3 점선 · rec | 생략 = 점선 "생략", 실패 = rec 막대 + ✕ 아이콘 | 있음 | 고침 | #12 는 캔버스처럼 10줄(생략된 "DESCRIBE → 401" · "SETUP audio" 포함) — 지난 판은 대조 가짜 데이터에 생략 단계 detail · SETUP audio 가 빠져 9줄이었다(화면 규칙은 그대로) |
| S7-04 | 권고 | 있음 | 같음 | 띠 | "▲ 권고 GOP 2.0초 → **1.0초** GovLength 40 → 20 ?" [카메라에 적용] | wb · wl · evt | ▲ 아이콘 + "권고" | 있음 | 고침 | 확인 줄 "스트림 재시작 · 녹화 공백 약 1초 [취소] [적용]". [적용] = closeApply — 줄을 닫고 "ⓘ 보내지 않음 · 카메라 설정 쓰기는 서버 준비 중(2단계)" |
| S7-05 | 시도 기록 | 있음 | 같음 | 표 | 머리 "시도 기록 · 최근 50회 · ? · [전체 / 실패 · 끊김]", 끝줄 "#9 끊김 → 녹화 공백 8.2초 [녹화 무결성 보기]" | okt · rect · evt | 결과 칸 = 아이콘 + 글자 | 있음 | 고침 | **끊김 줄의 시각 = 끊긴 때**(시작 + FAILED t_ms — 캔버스 "#9 14:31:49.640", 이번에 고침. 지난 판은 시도 시작 14:20:02.000). 오늘 끊김 수도 끊긴 때로 센다. 끊김 줄은 경로 · 첫 I-frame "—" |
| S7-06 | 프레임 지연 | 있음 | 같음 | 카드 4 · 표 6열 · 분포 카드 | "프레임 지연 ? [측정 프레임 1,200] [1분 / 10분 / 1시간] 측정 초기화" · 표 구간 · p50 · p95 · p99 · 목표 · 판정 | rs(합계 줄) | 판정 = 아이콘 + 글자 | 있음 | 고침 | 비교 이미지를 값이 찬 상태(캔버스 10분 값 · 1분 동안 20 fps)로 다시 만듦. 창 · 초기화가 값을 바꾸는지 단위 시험이 확인. p95 칸 · 분포 막대 · 시스템 추가 지연 · 라이브 시작은 남김(5절) |
| S7 권한 | camera.manage | — | — | — | Help "camera.manage 권한이 없으면 권한 안내" | — | — | — | 남김 | 설계 문서 · 캔버스는 camera.diagnose, PRD REST 표(`GET /cameras/{id}/diagnostics` → camera.manage)와 서버 역할 표에는 camera.diagnose 가 없다 — 5절 |

### S18 시스템 상태

| 요소 ID | 이름 | 있음 | 위치 | 크기 | 글 | 색 토큰 | 상태 표시 | `?` | 판정 | 메모 |
|---|---|---|---|---|---|---|---|---|---|---|
| S18 머리 | 제목 · ? · 문제 n건 · 갱신 · 예시 상태 · 진단 패키지 | 있음 | 같음 | 48 | 같음 | tb | 배지(triangle/x-circle + "문제 n건") | 있음 | 고침 | **[진단 패키지 내보내기] 켜짐**(system.config) — 사유(필수) · 패키지 비밀번호(선택) 창 → `POST /api/v1/system/diagnostics {reason, password?}` → 받은 패키지를 파일로(서버 준비 중이면 알림만). 권한 없으면 비활성 + 툴팁. 암호 ERROR 가 만든 진행 중 공백은 카메라마다 세지 않고 암호 문제 하나로 센다(캔버스 4건 → 5건 의 +1) |
| 서버 끊김 띠 | 서버 응답 없음 | 있음 | 머리 아래 전체 폭 | 띠 | "▲ 서버 응답 없음 18초 · 아래는 14:31:47 값 · 다시 연결 중 ?" [다시 시도] | wb · wl | ▲ 아이콘 + 글자 | 있음 | 고침 | 본문 55% 흐림. **흐린 채로 S18-04 표를 다시 채우면 줄이 한 띠로 겹치던 것을 고침** — 표 줄을 미리 만들어 두고 글 · 보이기만 바꾼다. 예시(서버 끊김)는 고르기 18초 전을 마지막 값으로 본다(캔버스 "18초 · 14:31:47") |
| S18-07 | 암호 모듈 ERROR 복구 | 있음 | 머리 아래 카드 | 2px rec 테두리 | "✕ 암호 모듈 ERROR · NODE-A 녹화 중지 14초 · 10대 · HH:MM:SS 부터 ?" + 단계 카드 "1 자가시험 재실행" · "2 NODE-B 로 전환" · "3 자동 강등 · ERROR 60초 지속 시 NODE-B 승격 · 46초 남음" | bb · rec · rect | x-circle 아이콘 + 글자 | 있음 | 고침 | 노드 이름 = `/cluster/status` 이름(없으면 "이 노드" · "다른 노드"). **예시에서도 [재초기화 실행] 켜짐**(runReinit) — 서버에 보내지 않고 캔버스처럼 idle → fail("✕ 실패 · KAT ARIA-256-GCM 불일치(예시) · 시각 · 감사 기록됨 [다시 실행]"). 실제 ERROR 는 사유 · 비밀번호 → `POST /system/crypto/reinit`. 예시 ERROR 시작 = 고른 때 − 14초 |
| 시계 띠 | 카메라 시계 어긋남 n대 | 있음 | 본문 맨 위 | 띠 | "▲ 카메라 시계 어긋남 2대 · 이름 오차 … · 녹화 시각은 서버 시계 기준 · 시각 맞춤 권고 [시각 오차 보기]" | wb · wl | ▲ | — | 같음 | 1분 넘게 2초 넘게 어긋난 카메라만. 암호 ERROR 일 때는 숨김 |
| S18-02 | 상태 카드 6 | 있음 | 같음 | 값 17/600 | 이름 + 링크 · 아이콘 + 값 · 설명 | okt · evt · rect | 아이콘 + 값 | (화면 ?) | 고침 | 암호 모듈 카드 설명 "NODE-A · 14:30:02 부터"(노드 이름). 암호 ERROR 일 때 녹화 "0 / n · 암호 모듈 ERROR · 14초" · 연결 "연결은 유지 · 저장 안 됨" · 이중화 "B 승격 가능 · 증인 정상". 저장 · 라이선스는 남김 |
| S18-01 | 녹화 무결성 | 있음 | 왼쪽 큰 카드 | 칸 20 | 머리 "녹화 무결성 · 최근 24시간 · 칸 = 1시간 · ? · 범례", 끝줄 "정상 n대 접힘 [모두 보기] … 스트림 진단" | lane · bb/bl/rec · wb/wl | 공백 = x-circle 아이콘, 시각 신뢰 낮음 = question 아이콘, 기록 없음 = 점선 + "–" | 있음 | 남김 | 칸 · 범례의 ✕ · ? 는 디자인 시스템 3절 끝("문서 · 캔버스의 기호는 표기법, 앱에서는 SVG 아이콘 — 글리프는 컬러 이모지로 대체될 수 있다")대로 아이콘. 범례 "– 기록 없음"(캔버스 "– 스케줄 외")은 서버에 스케줄 구간이 없어서 — 5절 |
| S18-04 | 시각 오차 | 있음 | 오른쪽 맨 위 | 표 3열 · 4줄 | "서버 시계 · NTP 10.0.0.10 +0.003초 ✓ 동기" · "별관 BulletCam5 −3분 12초 ▲ 시각 맞춤 권고" · "별관 DomeCam4 +41.0초 ▲" · "정문 PTZ-01 +2.4초 ○ 지켜보는 중 40초" | okt · evt · tx4 | 아이콘 + 글자(◆ 미동기 = diamond) | 있음 | 고침 | 캔버스처럼 2초 넘게 어긋난 카메라만 줄로(지난 판의 "나머지 카메라 7대 · 2초 안" 줄은 빼고 표 툴팁으로). 대조 데이터는 정문이 21초 늦게 넘어 40초째. 확인 줄의 대상 · 사유 · 대상 수 입력은 위험 동작 규칙이라 남김(5절) |
| S18-05 | 암호 모듈 | 있음 | 오른쪽 | 카드 | NODE-A(아이콘 + 상태) · NODE-B · 자가시험 · KEK + 링크 "저장소 · 키" | okt · tx4 | 아이콘 + 글자 | 있음 | 고침 | 줄 이름 = 노드 이름(캔버스 NODE-A · NODE-B, cluster.manage 가 없으면 "이 노드 · Active" · "상대 노드"). 자가시험 = 재초기화가 KAT 에서 실패하면 "✕ HH:MM:SS 재시험 실패", ERROR 면 "이후 ERROR · 시각은 서버 준비 중". NODE-B 상태 · KEK 는 남김 |
| S18-03 | 디스크 | 있음 | 오른쪽 | 카드 | 서버 준비 중 | — | — | 있음 | 남김 | 서버 계약 없음 |
| S18-06 | 이 클라이언트 | 있음 | 오른쪽 아래 | 카드 | 디코더 HW/SW · GPU · 렌더 · 자동 조치 | okt · evt | 아이콘 + 글자 | 있음 | 같음 | |
| S18 권한 · 진입 | system.view · "창 › 시스템 상태" | — | — | — | — | — | — | — | 남김 | 5절(서버에 system.view 가 없다 · 창 메뉴는 공용 시험이 막는다) |

## 3. 화면 상태 대조표

| 상태 | 클라이언트에서 띄운 방법 | 판정 | 메모 · 이미지 |
|---|---|---|---|
| 불러오는 중 | 첫 응답 전(S7-state · S18-02-state · S18-01-state · S18-04-state = loading) | 같음 | ScreenState 회색 자리 |
| 빈 상태 | 카메라 0대(S7 · S18-01 "등록된 카메라가 없습니다" + 다음 행동), 지연 = 이 카메라를 보고 있지 않음 | 같음 | 시험 diagnostics-latency-empty.png |
| 오류 | S18 서버 응답 없음 → 띠 + 직전 값 흐리게 + [다시 시도], S7 은 ScreenState 오류 + 다시 시도 | 고침 | img/health/Health-stale-after.png(캔버스 "서버 끊김" 과 나란히 — 표 겹침 고친 뒤) |
| 권한 없음 | S7 403 → 권한 안내(camera.manage). 버튼: [카메라에 적용](camera.manage) · [재초기화 실행] · [진단 패키지 내보내기](system.config) · [일괄 NTP 적용…](camera.manage) 비활성 + "권한: … 필요" | 고침 | 단위 시험 DiagnosticsAdviceConfirmStep · HealthCryptoReinitFlow · HealthDiagnosticsPackage · HealthClockSkewAndNtpConfirm |
| 서버 준비 중 | 녹화 큐 · GOP 측정 · 인코더 쓰기 · 시험 연결 · 디스크 · 라이선스 · 일괄 NTP 적용 · 진단 패키지(서버가 404/501 이면 알림) | 같음 | 엔드포인트는 ? · 툴팁에 |
| 서버 전환 중 | 서버 끊김 띠와 같은 경로(재시도 1 · 2 · 4 · 8초, 값 유지) | 같음 | |
| 암호 ERROR(캔버스 예시 상태) | health `kcrypto_state=ERROR`, 또는 예시 [암호 ERROR](v.pick) | 고침 | img/health/Health-crypto-after.png(idle) · Health-crypto-fail-after.png(runReinit 뒤 — 캔버스 `{"view":"crypto","reinit":"fail"}`) |

## 4. DCLogic 핸들러 대조(구현 여부)

| 보드 | 핸들러 | 버튼 | 캔버스 전환 | 클라이언트 | 구현 | 시험 |
|---|---|---|---|---|---|---|
| S7 | chRec · chLive | 녹화 · 메인 / 라이브 · 서브 | ch → 라이브면 닫힘 카드 | `setChannel` | 됨 | DiagnosticsShowsStatsAndAttempts |
| S7 | tabConn · tabLat | 연결 / 지연 | tab → 보기 | `setView` | 됨 | 같음 · DiagnosticsLatencyReadsOpenTile |
| S7 | openApply | 카메라에 적용 | apply=true → 확인 줄 | `setApplyOpen(true)` | 됨 | DiagnosticsAdviceConfirmStep |
| S7 | closeApply(취소 · 적용) | 취소 · 적용 | apply=false | `setApplyOpen(false)` · `runApply`(보내지 않음 · 2단계) | 됨 | 같음 |
| S7 | fAll · fBad | 전체 / 실패 · 끊김 | filter | `setBadOnly` | 됨 | DiagnosticsShowsStatsAndAttempts |
| S7 | w.pick | 1분 · 10분 · 1시간 | win → 값 | `setWindow` — 고른 창의 표본으로 다시 그림 | 됨 | DiagnosticsLatencyReadsOpenTile(창마다 PC 합계 p99 · 측정 프레임이 바뀌는지) · LatencyWindowAggregates |
| S7 | (핸들러 없음) | 측정 초기화 · 로그 내보내기 · 녹화 무결성 보기 · 시험 연결 열기 | — | `resetLatency`(표본이 있을 때 0 으로) · `exportLog` · system.health 의도 · 비활성 | 됨 | DiagnosticsLatencyReadsOpenTile · DiagnosticsExportsLog |
| S18 | v.pick | 예시 상태(현재 · 암호 ERROR · 서버 끊김) | view · reinit=idle | `setPreview` — 그 상태로 그리고 "예시 — 실제 상태 아님", 재초기화 단계는 idle 로(같은 예시를 다시 골라도). 서버 상태는 바꾸지 않는다 | 됨 | HealthPreviewAndCluster(fail → pick → idle) |
| S18 | runReinit | 재초기화 실행 · 다시 실행 | reinit idle → fail | `runReinit` — 실제 ERROR = 재인증 창 → `POST /system/crypto/reinit` → busy · ok · fail, 예시 = 보내지 않고 idle → fail | 됨 | HealthCryptoReinitFlow(단추 클릭 → 창 · 다시 실행) · HealthPreviewAndCluster(예시 단추) |
| S18 | openNtp | 일괄 NTP 적용… | ntp=true | `setNtpOpen(true)` | 됨 | HealthClockSkewAndNtpConfirm |
| S18 | closeNtp(취소 · 적용) | 취소 · 적용 | ntp=false | `setNtpOpen(false)` · `runNtp`(대상 · 사유 · 대상 수 입력 뒤, 보내지 않음 · 3단계) | 됨 | 같음 |
| S18 | (핸들러 없음) | 진단 패키지 내보내기 · 칸 클릭 · 모두 보기 · 스트림 진단 · 카드 링크 · 시각 오차 보기 · 전환 확인으로 | — | `askDiagnostics` · playback.open · setShowAll · camera.diagnose · settings.open · 스크롤 | 됨 | HealthDiagnosticsPackage · HealthCardsIntegrityAndOffline |
| S7 · S18 | setTheme | AppBar | 테마 | 공용 AppBar | 됨(공용) | — |

## 5. 남긴 차이와 이유

| 요소 ID | 차이 | 이유 |
|---|---|---|
| S7-02 녹화 큐 · fps/GOP | 녹화 큐 "—", GOP 는 서버가 주면 보임 | 서버 기능 — diagnostics `stats` 에 `gop_ms` · `gov_length` · `codec` · 녹화 큐가 없다 |
| S7-02 패킷 손실 | "0개"(캔버스 "0.00%") | 서버는 누적 손실 개수만 준다 |
| S7-04 [적용] | 줄을 닫고 "보내지 않음" | 서버 기능 2단계 — 인코더 쓰기 REST 가 계약에 없다 |
| S7-01 [시험 연결 열기] | 비활성 | 서버 기능 — 30초 시험 연결 엔드포인트 없음 |
| S7-06 p95 · 분포 막대 · 시스템 추가 지연 · 라이브 시작 | p95 "—"(카드는 p99 를 보인다), 분포 = 빈 상태, 두 카드 "—", PC 합계 판정 "판정 보류"(p50 < 40 < p99 이면 p95 를 모른다) | 공용 부품 — `video::LivePipeline::latency()` 가 최근 300 프레임의 p50 · p99 만 공개. 시스템 추가 지연은 서로 다른 시계를 빼지 않는다(R18) |
| S7-06 창 값 | p50 = 1초 표본의 중앙값, p99 = 최댓값 | 위와 같음 |
| S7 권한 이름 | camera.manage(캔버스 · 설계 문서 camera.diagnose) | 문서 충돌 — PRD REST 표(1513행)와 서버 역할 표에 camera.diagnose 가 없다. 서버 계약을 따른다(공용 요청: 설계 문서 정정 또는 서버 권한 추가) |
| S7 · S18 SectionHeader `?` | 묶음 머리의 `?` 가 줄 오른쪽 끝 | 공용 부품 — `kit::SectionHeader` |
| S18 권한 system.view | 확인하지 않는다(로그인만 하면 연다) | 문서 충돌 — 설계는 "system.view 가 없으면 메뉴에 없음", PRD `GET /system/health` 는 "로그인" 이고 서버 역할(시스템관리자 포함)에 system.view 가 없다. 클라이언트가 막으면 아무도 못 연다(공용 요청: 권한 정의) |
| S18 진입 "창 › 시스템 상태" | 메뉴 항목 없음 — 상태 표시줄 · 의도(system.health) · 단축키로 연다 | 공용 시험 — tests/app 이 주 메뉴 하위 메뉴 수를 고정해 `host->addToolWindow` 를 못 쓴다(공용 요청) |
| S18 진단 패키지 응답 | `{name, content_b64}` 면 그 바이트, 그 밖의 JSON 은 받은 그대로 .json 저장 | 계약(PRD R22.3)이 응답 모양을 정하지 않았고 `RestClient` 는 JSON 만 받는다(공용 요청: 응답 모양 · 내려받기 방식 확정) |
| S18-02 라이선스 · 인증서 · 저장 | "—" | 서버 기능 — `/system/health` 에 인증서 남은 날 · 채널 수 · 볼륨 사용률이 아직 없다 |
| S18-03 디스크 | 서버 준비 중 | 서버 계약 없음(S.M.A.R.T.) |
| S18-05 NODE-B 상태 · KEK · 자가시험 시각 | 서버 준비 중 | 서버는 연결한 노드의 `kcrypto_state` 만 준다 |
| S18-01 범례 "– 기록 없음" | 캔버스 "– 스케줄 외" | 서버 기능 — timeline 에 스케줄 구간이 없어 "24시간 기록 없음" 만 안다 |
| S18-01 칸 기호 | ✕ · ? 글자 대신 x-circle · question 아이콘 | 디자인 시스템 3절 끝 · 7절(상태 기호는 SVG 아이콘, 글리프 0개) |
| S18-01 줄 순서 | 진행 중 공백 두 대의 순서(후문 BulletCam9 · 지하 DomeCam8)가 캔버스와 반대 | 정렬 = 진행 중 먼저 · 공백 합계 큰 것 먼저(캔버스 표의 예시 순서는 규칙이 없다) |
| S18-07 ③ 남은 초 · 중지 경과 | 이 PC 가 ERROR 를 처음 본 때부터, 예시는 고른 때 − 14초 | 서버 기능 — health 에 ERROR 시작 시각이 없다. 캔버스의 "녹화 중지 2분 14초" 와 "46초 남음" 은 60초 규칙으로 함께 성립하지 않아 남은 초(46초)를 맞췄다 |
| S18-07 ② 예상 공백 | R7.6 식(승격 0.3~1초 + 오늘 빠른 재연결 평균~최대) | 서버 기능 — 전환 예상 공백을 서버가 주지 않는다 |
| S18-02 이중화 상대 노드 | `witness_reach` · `lag_ms` 가 없으면 그 말을 뺀다 | 서버 기능 — PRD 추가 필드 |
| S18-04 확인 줄 | 대상 이름 · 사유 · 대상 수 입력이 더 있다 | 공통 규칙 — 위험 동작(일괄 적용)은 영향 · 사유 · 2차 확인 |
| S18-04 서버 시계 대상 글 | "서버 시계 · NTP 10.0." 에서 잘림 | 오른쪽 열 340 안에서 앱 글꼴 폭이 캔버스보다 넓다(셋째 열 상태 글을 줄이지 않았다) |
| S18 예시 [다시 시도] | 서버 끊김 예시에서는 꺼짐(캔버스 띠에는 단추가 없다) | 예시는 실제로 끊긴 것이 아니다 — 실제 끊김에서만 켠다 |

## 6. 전후 이미지(`img/health/`) — 모두 왼쪽 캔버스(같은 상태) · 오른쪽 클라이언트
- Diagnostics-base-before.png · Diagnostics-base-after.png — 연결 보기(#12 10줄 · #9 14:31:49.640 · STREAMING 14:31:58 부터)
- Diagnostics-apply-after.png — `{"apply":true}` 권고 확인 줄(openApply)
- Diagnostics-latency-after.png — `{"tab":"lat"}` 지연 보기, 값이 찬 상태(측정 프레임 1,200 · 10분)
- Diagnostics-closed-after.png — `{"ch":"live"}` 라이브 채널 닫힘
- Health-base-before.png · Health-base-after.png — 현재(시각 오차 4줄 · 정문 지켜보는 중 40초 · 갱신 14:32:05)
- Health-ntp-after.png — `{"ntp":true}` 일괄 NTP 확인 줄(openNtp)
- Health-crypto-after.png — `{"view":"crypto"}` 예시 암호 ERROR(NODE-A · NODE-B · 46초 남음)
- Health-crypto-fail-after.png — `{"view":"crypto","reinit":"fail"}` runReinit 뒤(실패 · 다시 실행 · 자가시험 재시험 실패)
- Health-stale-after.png — `{"view":"stale"}` 예시 서버 끊김(18초 · 14:31:47 · 표 겹침 없음)

## 7. 다룬 SB 흐름 · 시나리오(헤디드 — 이 카드에서는 돌리지 않음: 같은 PC 의 다른 작업과 포트가 겹친다)
- S7 단독 — `apps/nvr-client/e2e/scenarios/s7-diagnostics.json`(chLive · chRec · fBad · fAll · tabLat · w.pick · 측정 초기화 · tabConn). 고정 쉼(pause)을 모두 빼고 조건 대기(`wait` property/value)로, 상태 단계마다 `expect` 를 단다
- S18 단독 — `apps/nvr-client/e2e/scenarios/s18-health.json`(v.pick 암호 ERROR → runReinit 예시 → 서버 끊김 → 현재, 각 grab). 같은 방식
- SB11 녹화 공백 감지 → 원인 분리 — `s18-sb11-gap.json`(S18 → [진단] → S7 → 다시 S18)
- SB16 시각 동기 — `s18-sb16-clock.json`(S18-04 → S7-02 시각 동기)

## 8. 시험
- `ctest --test-dir build/check -C Release -R "^Health"` — 25건 통과(HealthLogic 10 · HealthScreensTest 12 · HealthFidelity 2 · HealthInstall 1)
- 새로: HealthDiagnosticsPackage(사유 · 비밀번호 · 저장 · 501 · 권한) · HealthTimeRowsStayLaidOutWhenDimmed(흐림 아래 표 줄 배치). 고친 것: 재초기화를 단추 클릭으로 · 측정 초기화를 표본이 있을 때 · w.pick 이 값을 바꾸는지 · v.pick 이 reinit 를 idle 로 · 끊김 줄 시각 · HealthFidelity 의 표 배치 단언
