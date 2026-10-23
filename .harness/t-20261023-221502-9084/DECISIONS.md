# DECISIONS — c5 (RTSP 클라이언트)

## 1. 서버가 Basic 과 Digest 를 함께 제안할 때 어느 쪽으로 답할지
- options: (a) Digest 우선(SHA-256 → MD5 → Basic, ffmpeg · VLC 와 같은 순서) / (b) Basic 이 있으면 Basic, 없으면 Digest(SHA-256 → MD5)
- chosen: (b)
- why: 빠른 재연결(R3.4-1)의 선제 Authorization 이 401 왕복을 없애려면 서버 상태가 필요 없는 방식이어야 한다. 직접 확인해 보니 mediamtx(gortsplib)는 nonce 를 연결마다 새로 만들고, 거절한 뒤 약 2초 기다렸다가 연결을 닫는다. 그래서 (a)로는 캐시 nonce 를 쓴 선제 Digest 가 늘 실패해 재연결 때마다 2초와 TCP 재연결이 더 든다. 카드의 시험("cache() 로 다시 연결하면 DESCRIBE 401 왕복이 없다")도 [basic, digest] 를 켠 mediamtx 에서는 (b)일 때만 통과한다. RTSP 는 평문이라 Digest-MD5 의 보호도 제한적이다.
- effect: Basic 을 받는 카메라에는 연결마다 비밀번호가 base64 로 실린다. Digest 만 제안하는 카메라(대부분의 Hikvision · Dahua 기본값)는 Digest 를 쓰고, 캐시 nonce 가 만료되면 새 challenge 로 한 번 더 한다. 순서는 `src/rtsp/auth.cpp` 의 `chooseChallenge` 순위 세 줄만 바꾸면 되돌릴 수 있다. 그러면 `auth_test.cpp` 의 `ChooseChallenge` 와 `rtsp_client_test.cpp` 의 `cache["auth"]["scheme"] == "basic"` 을 함께 고쳐야 하고, 401 없는 재연결 시험은 mediamtx 에서 실패한다.

## 2. 선제 Digest 가 거절된 뒤 서버가 연결을 닫을 때
- options: (a) FAILED(network) 로 끝낸다 / (b) 같은 시도 안에서 새 TCP 연결을 열고 challenge 부터 다시 받는다
- chosen: (b)
- why: PRD 의 "nonce 만료 시 한 번 더"를 mediamtx 같은 서버에서도 지키려면 이 방법뿐이다. 다시 연결할 때는 앞 연결의 nonce 를 버린다. 서버가 nonce 를 연결마다 만들기 때문이다.
- effect: 단계 로그에 RESOLVE · TCP_CONNECT 가 두 번 나온다. 다시 연결하는 것은 한 번뿐이다(`resume_`).

## 3. fast_start 의 SETUP 이 4xx 일 때 "일반 경로" 로 어떻게 돌아갈지
- options: (a) 같은 연결에서 DESCRIBE 를 이어 보낸다 / (b) 연결을 닫고 새로 연결해 DESCRIBE 부터 한다
- chosen: (b)
- why: 4xx 뒤에 연결을 닫는 서버(401 뒤 mediamtx)와 닫지 않는 서버를 같은 코드로 다룰 수 있다. 드문 경로라 왕복이 하나 더 드는 것은 문제가 되지 않는다. SETUP 이 401 이면 캐시 challenge 를 버린다.
- effect: SETUP(ok=false, "fast_start … → 일반 경로") 다음에 RESOLVE · TCP_CONNECT · DESCRIBE … 가 이어진다.

## 4. SR 이 시각 기준을 조금 바꿀 때(수신 시각 기준 → SR 기준 전환, SR 사이 드리프트)
- options: (a) 바로 새 기준으로 옮기고, 뒤로 가면 discontinuity 를 세운다 / (b) 2초 미만의 보정은 슬루로 메운다(프레임 사이 미디어 시간의 10% 까지). 2초 이상이면 바로 옮기고 discontinuity 를 세운다
- chosen: (b)
- why: UDP 시험에서 첫 SR 이 첫 IDR 보다 늦게 오자 (a)로는 ts 가 2ms 뒤로 가 불연속이 생겼다. 수십 ms 보정 때문에 녹화 span 이 끊기면 안 된다. 출력 ts 는 SR 기준을 따라가면서 뒤로 가지 않으므로 "역행이나 2초 넘는 급변이면 discontinuity" 도 그대로 지켜진다.
- effect: 보정 동안 ts 간격이 최대 10% 줄거나 는다(1초 보정이면 약 10초 걸림). `RtpClock`(`src/rtsp/rtcp.cpp`)의 `/ 10` 과 `kJumpUs` 로 조정한다.

## 5. 캐시 JSON 의 controls 모양과 추가 키
- options: (a) 트랙 URL 배열 / (b) 객체 `{base, aggregate, video}`
- chosen: (b). Digest 일 때는 auth 안에 `qop` 도 넣는다(서버가 준 경우만).
- why: fast_start 는 DESCRIBE 응답 헤더(Content-Base)가 없어도 SETUP URL 과 PLAY 집합 URL 을 알아야 한다. qop 가 없으면 선제 Digest 가 qop=auth 를 요구하는 서버에서 형식이 틀린다.
- effect: 카드가 정한 최상위 키(auth · sdp · controls · session_timeout · transport · setup_pipelining)는 그대로이고, 캐시는 RtspClient 만 읽는다.

## 6. SETUP 파이프라이닝
- options: (a) 비디오 하나여도 다른 요청을 파이프라인으로 보낸다 / (b) 가능 여부(첫 SETUP 응답에 Session 이 있는지)만 캐시에 남긴다
- chosen: (b)
- why: 카드 범위의 수집은 비디오 트랙 하나만 SETUP 한다. PLAY 는 SETUP 응답의 Session 이 있어야 하므로 앞당겨 보낼 수 없다. PRD R3.4-2 의 대상은 비디오 · 오디오 SETUP 쌍인데, 오디오 수집(AAC · G.711 패스스루)은 이 카드 범위 밖이다.
- effect: `setup_pipelining` 은 캐시에 기록된다. 오디오 트랙을 더하는 카드가 이 값이 true 일 때 SETUP 을 연달아 보내면 된다(`rtsp_client.cpp` 의 `sendSetup`).

## 7. on_closed 를 부르는 때
- options: (a) 시도가 끝나면 늘(stop 포함) / (b) 실패하거나 끊겼을 때만(stop 으로 끝내면 부르지 않음)
- chosen: (b)
- why: ingest 는 on_closed 를 재연결 신호로 쓸 것이다. stop 에서도 부르면 의도한 정지가 재연결을 일으킨다. stop 은 어느 스레드에서나 부를 수 있으므로 "stop 뒤로는 어떤 콜백도 오지 않는다"고 정하는 편이 쓰는 쪽에 단순하다(계약은 이것을 정하지 않았다).
- effect: on_closed 앞에는 늘 FAILED 단계 이벤트가 온다. 헤더 주석에 적었다.
