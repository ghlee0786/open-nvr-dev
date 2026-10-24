# 분기점

## 1. 사다리의 다른 단계(stream ≥ 2)를 수집이 열지 않는 문제를 어디서 고치나
- options: ① 수집(CameraSessionManager)이 stream ≥ 2 를 `media_profiles[stream-2]` 로 연다(ladder.h 에 적힌 계약대로) · ② Media 서버/사다리 원천이 stream 0 · 1 만 고르게 줄인다
- chosen: ①
- why: `live/ladder.h` 가 "수집은 stream 을 profileForStream 으로 프로파일로 되돌려 쓴다" 고 정해 두었고 Media 시험(`OpenLiveWithTilePxChoosesLadderStepWithinSessionLimit`)도 stream 3 · 5 를 전제한다. ② 는 기존 시험을 약하게 만들고 사다리(작은 타일 → 작은 스트림)를 버린다. 바뀐 줄은 수집 한 파일(채널 이름 · URL 선택 · acquire/release 의 `0 : 1` 뭉개기 제거 · 채널 순회)뿐이다.
- effect: 라이브 프로파일이 녹화와 같거나(cam04 · cam06 · cam09 · cam10) 라이브가 third 인 카메라(cam01 · cam05 · cam07)도 작은 타일에서 sub 를 연다. 사다리 채널은 diagnostics · rtsp_cache 에 `live<N>` 이름으로 나온다. 되돌리려면 `acquireLive/releaseLive` 의 stream 을 다시 0/1 로 묶는다.

## 2. mediamtx 의 "challenge 없는 401" 을 RTSP 클라이언트에서 어떻게 다루나
- options: ① 선제 인증(캐시 nonce)이 거절됐고 challenge 가 없으면 인증을 비우고 DESCRIBE 를 다시(연결이 닫히면 새 연결에서) · ② 캐시 nonce 선제 인증을 아예 끈다
- chosen: ①
- why: 선제 인증은 다른 카메라에서 왕복을 줄이는 기존 설계(R3 의 fast_start)이고, 이미 "닫는 서버는 새 연결에서 challenge 부터" 경로가 있다 — 막힌 곳은 challenge 를 못 읽으면 바로 실패하던 한 줄이다.
- effect: 캐시가 남은 채 서버를 다시 띄워도 mediamtx 카메라가 "지원하는 인증 방식이 없다" 로 멈추지 않는다. 선제 인증이 아닌 401 에 challenge 가 없으면 예전처럼 unsupported 로 실패한다.

## 3. 타일의 "○ 녹화 안 됨" (서버에 recording_state 가 없음)
- options: ① 서버에 recording_state(카메라 목록 · SSE)를 만든다 · ② 클라이언트가 카메라의 recording.mode 등으로 추정한다 · ③ 고치지 않고 알려진 한계로 남긴다
- chosen: ③
- why: 디자인 문서가 "REC 는 서버 recording_state(세그먼트가 실제로 닫힘)로만" 이라 정했으므로 클라이언트 추정(②)은 그 뜻(연결됐는데 저장 안 되는 사고를 보이게)을 거스른다. ① 은 R15 판정(durable_us 감시) · SSE 를 서버에 새로 들이는 기능 추가라 "큰 구조 변경 금지"(다른 factory 가 서버를 고치는 중)에 걸린다.
- effect: 데모에서 모든 타일이 "○ 녹화 안 됨" 이다(실제 녹화는 health · check-playback 으로 확인). 서버가 recording_state 를 내면 클라이언트 코드 변경 없이 ● REC 가 켜진다.

## 4. 실서버 종단 시험을 어디에 두나
- options: ① `apps/nvr-client/tests/e2e/`(클라이언트 시험 폴더 규칙)에 두고 서버 통합 시험의 `server_env.cpp` 를 소스로 더한다 · ② `apps/nvr-server/tests/integration` 에 두고 Qt(nvrcli)를 링크한다
- chosen: ①
- why: 서버 시험은 Qt 없는 PC 에서도 빌드돼야 하고, 클라이언트 시험 폴더는 Qt 가 있을 때만 구성된다. 클라이언트 CMakeLists 에 `if(TARGET nvr_client_e2e_test)` 블록 하나만 더했다.
- effect: ctest 이름 `RealServer.LoginLayoutAndLiveVideoFromServerProcess`(실행 파일 `nvr_client_e2e_test`). nvr-server 를 먼저 빌드하도록 의존을 건다.

## 5. 데모 스크립트의 카메라 등록 경로
- options: ① 탐색 → 주소로 조사(`/discovery/probe`) → 조사 결과를 실어 `POST /cameras` · ② `onvif_url` 만 실어 등록하고 서버 자동 조사를 기다린다
- chosen: ①
- why: 목표가 "ONVIF 탐색/조사 REST 를 써서" 이고, 조사 결과(프로파일 · 해상도 · 코덱)를 등록 전에 보여 줄 수 있다. 탐색은 멀티캐스트가 막히면 0대라서 탐색 결과는 표시 · endpoint_ref 에만 쓰고 조사는 늘 주소로 한다.
- effect: 첫 실행 때 카메라마다 조사 결과(제조사 · 녹화/라이브 프로파일 · probe_state)를 출력한다.
