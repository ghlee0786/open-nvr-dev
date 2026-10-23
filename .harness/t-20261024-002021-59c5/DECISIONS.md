# DECISIONS — ONVIF 더미 카메라 시뮬레이터

## 1. "RTP 끊기(N초)" 고장 주입을 어떻게 만드는가
- options: ① 송출 ffmpeg 를 N초 멈췄다가 다시 띄움 ② 송출 ffmpeg 프로세스를 일시 정지(suspend)해 세션은 살리고 RTP 만 멈춤 ③ mediamtx API 로 읽는 세션만 kick
- chosen: ①
- why: 재인코딩 없이 확실히 재현되고 Windows · Linux 에서 똑같이 동작한다. ②는 재개 때 `-re` 가 밀린 프레임을 한꺼번에 보내고 mediamtx readTimeout(10초)에 걸려 결과가 들쭉날쭉하다. mediamtx 는 송출이 끊기면 읽던 세션을 바로 닫는다(확인함).
- effect: 끊긴 동안 DESCRIBE 는 404, 읽던 세션은 닫힌다. "세션은 살아 있고 RTP 만 안 옴"은 만들 수 없다(README 알려진 한계). 바꾸려면 onvif_sim.py `Sim._supervise_publisher` 에 suspend 동작을 더한다.

## 2. 인증 없이 허용하는 ONVIF 동작
- options: ① GetSystemDateAndTime 만 ② ONVIF Core 의 PRE_AUTH(GetSystemDateAndTime · GetServices · GetServiceCapabilities · GetCapabilities)
- chosen: ②
- why: 표준이 그렇고, 많은 실제 카메라가 그렇게 동작한다. NVR 은 어느 쪽이든 인증을 붙여 부르므로 시험에 손해가 없다.
- effect: onvif_camera.py 의 `@op(..., pre_auth=True)` 표시를 바꾸면 된다.

## 3. WS-Security 실패 응답의 HTTP 상태
- options: ① HTTP 400 + `s:Sender / ter:NotAuthorized`(SOAP 1.2 바인딩 · ONVIF Core) ② HTTP 401
- chosen: ① (HTTP Digest 실패 · 인증 정보 없음은 401 + WWW-Authenticate)
- why: 표준 형식. NVR 클라이언트(soap.cpp authRejected)는 400/401 · NotAuthorized 를 모두 거절로 본다.
- effect: `Camera.handle_soap` 의 반환 상태만 바꾸면 된다.

## 4. SetVideoEncoderConfiguration 에 맞는 미리 만든 영상이 없을 때
- options: ① 해상도 · 코덱이 variants 에 없으면 Fault, 나머지(GOP · fps · 비트레이트)는 값을 기록하고 가장 가까운 영상 ② 정확히 같은 영상이 없으면 모두 Fault ③ 그 자리에서 재인코딩
- chosen: ①
- why: 실행 중 재인코딩은 제약(4코어)에 어긋나고, ②는 NVR 의 "권고 적용"(GOP 1~2초 · 비트레이트 상한) 시험이 대부분 실패한다. 카메라가 보고하는 값은 요청 값이라 NVR 쪽 흐름은 그대로 시험된다.
- effect: 보고 값과 실제 영상의 GOP · fps · 비트레이트가 다를 수 있다(status 의 `configured` 와 `file` 로 보인다). 더 정확히 하려면 config 의 `variants` 를 늘린다.

## 5. `up` 때 반복 영상이 없으면
- options: ① 오류로 끝내고 setup 을 하라고 알림 ② 자동으로 setup 을 먼저 함
- chosen: ①
- why: 기본 구성 setup 은 수 분 걸려, `up` 이 말없이 오래 인코딩하면 멈춘 것처럼 보인다. 명령 역할도 목표 명세대로 나뉜다.
- effect: `onvif_sim.py` `Sim.start` 의 missing_media 검사에서 `simmedia.setup` 을 부르게 바꾸면 ②가 된다.

## 6. WS-Discovery 소켓
- options: ① 소켓 하나가 모든 카메라를 대신 응답(카메라마다 ProbeMatches 한 개) ② 카메라마다 소켓/주소
- chosen: ① + 3702 를 SO_REUSEADDR 로 열고, 시험 구성은 UDP 23702 를 쓴다
- why: 카메라가 모두 같은 IP 라 ②도 결국 같은 주소다. Windows 의 Function Discovery 가 3702 를 쓰고 있을 수 있어 같이 열어야 한다. 그러면 유니캐스트가 어느 소켓으로 갈지 보장되지 않아 시험은 다른 포트로 한다.
- effect: 응답 IP 가 모두 같다(EPR 로 구분). `discovery_port` 로 바꿀 수 있다.

## 7. 목록에 없는 Media2 GetVideoEncoderConfigurationOptions · 각 서비스 GetServiceCapabilities · Search EndSearch 를 넣는가
- options: ① 목록에 있는 것만 ② NVR 조사 코드가 실제로 부르는 것도 넣음
- chosen: ②
- why: NVR 서버 probe.cpp 5단계는 Media2 카메라에 Media2 `GetVideoEncoderConfigurationOptions` 를 부른다 — 없으면 조사가 `partial` 이 된다. GetServiceCapabilities 는 GetServices 의 기능 조각을 재사용해 몇 줄이다.
- effect: 응답 몇 개가 더 있다. 빼려면 해당 `@op` 를 지운다.

## 8. 시험용 영상을 어디에 두는가
- options: ① 기본 media_dir(`nvr-deps/sim-media`, 이름 `t01_*` `t02_*`)에 남겨 다음 실행에서 재사용 ② 시험마다 임시 폴더에 만들고 지움
- chosen: ①
- why: 바쁜 PC 에서 setup 이 1분 가까이 걸려 매 ctest 마다 인코딩하면 검사 시간이 크게 는다. 파일 이름에 인코딩 값이 들어 있어 구성이 바뀌면 자동으로 새로 만든다.
- effect: nvr-deps/sim-media 에 시험용 작은 파일 12개(약 2.4MB)가 남는다. 바꾸려면 tests/cameras_test.json 의 `media_dir` 를 준다.

## 9. 구독을 만들 때 현재 상태(Initialized)를 보내는가
- options: ① 보냄(실제 카메라 동작) ② 안 보냄
- chosen: ①
- why: 실제 카메라처럼 해야 NVR 이 첫 메시지 묶음(Initialized)을 거르는 처리를 시험할 수 있다. SetSynchronizationPoint 도 같은 것을 보낸다.
- effect: 첫 PullMessages 에 상태형 토픽 수만큼 Initialized 메시지가 온다.

## 10. 스냅샷 URL 인증
- options: ① HTTP Digest 필요 ② 인증 없음
- chosen: ①
- why: 대부분의 실제 카메라가 스냅샷에도 Digest 를 요구하고, NVR 이 스냅샷을 가져올 때 인증을 붙이는지 시험할 수 있다.
- effect: `Camera.handle_snapshot` 의 check_auth 를 빼면 ②.
