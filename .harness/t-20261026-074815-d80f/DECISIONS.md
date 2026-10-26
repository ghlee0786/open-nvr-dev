# 결정 기록 — t-20261026-074815-d80f (실 카메라 시험 경로)

## 1. PTZ 확인 경로 — 서버에 PTZ REST 가 없다
- options: (a) 서버에 `/api/v1/cameras/:id/ptz` 와 ONVIF PTZ 이동 코드를 새로 만든다 · (b) 스모크 스크립트가 카메라에 ONVIF PTZ(ContinuousMove → Stop → AbsoluteMove, GetStatus)를 직접 보낸다
- chosen: (b)
- why: 목표는 "PTZ 가 있으면 작은 이동 · 원위치를 확인" 이고 서버 PTZ 기능 추가는 요청 밖이다(범위 확장 금지). 클라이언트 PtzPanel 도 이미 '서버 준비 중' 을 보인다. pattern: follow-recommended
- effect: 결과 표 (g) 는 카메라의 ONVIF PTZ 동작을 확인한다(서버 경로 아님 — 표에 그렇게 적는다). 서버 PTZ REST 가 생기면 `scripts/real-camera-smoke.py` 의 `cmd_ptz` 를 REST 호출로 바꾼다.

## 2. 이벤트 구독 (f) 의 수신 판정 근거
- options: (a) 이벤트 저장소(`/api/v1/events`)에 알림이 오르게 서버를 고친다 · (b) 서버 PullPoint 구독기가 남기는 서버 로그 `onvif.notification` 으로 판정한다
- chosen: (b)
- why: `OnvifManager::setEventSink` 를 앱이 아직 잇지 않아 알림은 로그로만 남는다 — 실 카메라 고유 결함이 아니라 기능 미연결이라 이 작업 범위 밖. pattern: follow-recommended
- effect: 판정은 서버 로그를 읽는다. sink 를 이으면 스크립트를 `/api/v1/events?types=onvif.notification` 조회로 바꾼다.

## 3. 측정 도우미 언어 — Media · SSE · PTZ 를 Python 으로
- options: (a) PowerShell 5.1 에서 SslStream · 바이트 파싱으로 모두 · (b) ps1 이 흐름 · REST · 표를 맡고 바이너리 Media · SSE · SOAP 은 Python 도우미(`scripts/real-camera-smoke.py`)
- chosen: (b)
- why: 저장소에 Python Media 클라이언트(`.dev/check-playback.py`)와 Python 도구(onvif-sim)가 이미 있다. pattern: reuse
- effect: python 이 PATH 에 있어야 한다(e2e · 데모와 같은 조건).

## 4. 라이브 프로파일 자동 선택에 fps 하한을 둘까(PRD 계약 변경)
- options: (a) PRD 그대로(너비 ≤ 1280 중 최대) 두고 결과 표에 적기만 · (b) 너비 ≤ 1280 중 FrameRateLimit 10fps 이상(모르면 이상)을 먼저, 없으면 지금처럼 · (c) fps 를 해상도와 곱한 점수
- chosen: (b) — 같은 해상도 · 코덱이면 fps 높은 것(녹화 포함)도 더했다
- why: TRUEN 실 카메라가 1024×768 5fps 보조 프로파일을 알려 라이브가 5fps 로 뽑혔다(실 카메라에서만 드러남). (b) 는 기존 규칙을 거의 그대로 두는 가장 작은 변경. pattern: follow-recommended
- effect: PRD 829행 · `probe.h` 의 `kMinLiveFps`(10). 이미 등록된 카메라의 live_profile 은 다시 조사할 때 바뀐다. 하한을 바꾸려면 `kMinLiveFps` 와 PRD 를 함께 고친다.

## 5. 결과 표 스크린샷 · 측정 원본 위치
- options: (a) 스크린샷을 docs/cert 에 커밋 · (b) data/ 에만
- chosen: (a) `docs/cert/real-camera-smoke-2026-10-26-client.png` 와 표만 커밋, 서버 로그 · sse.jsonl · results.json 은 `data/realcam/slot-NN`(git 밖)
- why: 목표가 "스크린샷을 남긴다" · 결과 표와 함께 봐야 한다. 로그에는 카메라 주소 이외 비밀이 없지만 커밋할 필요가 없다. pattern: record
- effect: 다시 돌리면 같은 날짜 파일을 덮는다(`-Report` 로 바꿀 수 있다).

## 6. GET /cameras 의 recording_state — 판정할 수 없을 때
- options: (a) 받는 중 아니면 모두 gap · (b) 받는 중 = recording, 녹화 끔 = not_recording, 그 밖(연결 중 · 끊김)은 싣지 않고 SSE gap 에 맡김
- chosen: (b)
- why: 서버가 공백 시작 시각(since_us) · 이유를 아직 따로 들고 있지 않아 (a) 는 막 등록한 카메라에도 거짓 공백 경보를 낸다. 클라이언트는 필드가 없으면 중립("녹화 상태 모름")이다. pattern: follow-recommended
- effect: R15 녹화 무결성 감시(durable_us)가 생기면 gap · reason · since_us 를 채운다.

## 7. SOAP 의 Expect: 100-continue 를 어떻게 끌까
- options: (a) `CPPHTTPLIB_EXPECT_100_THRESHOLD=0` 을 컴파일 정의로 · (b) 요청마다 빈 `Expect` 헤더를 미리 넣는다
- chosen: (b)
- why: httplib 는 헤더 전용이라 매크로를 일부 대상에만 주면 같은 inline 함수가 다르게 컴파일돼 ODR 위반이 된다(httplib 를 api · cluster · onvif 가 함께 쓴다). 빈 Expect 는 RFC 9110 상 유효하고 세 카메라 모두 200 으로 받았다(Python 으로 확인). pattern: follow-recommended
- effect: `soap.cpp` 한 곳. 다른 httplib 클라이언트(클러스터)는 그대로다.
