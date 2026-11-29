# ONVIF 더미 카메라 시뮬레이터 (`tools/onvif-sim`)

실제 카메라 없이 NVR 서버(`apps/nvr-server`)의 Discovery · 기능 조사(PRD R5) · RTSP 수집(R3) · 녹화 · 이벤트 · PTZ ·
장애 대응 · 스트림 사다리(R20)를 시험하기 위한 ONVIF 카메라 시뮬레이터다. 기본 구성은 서로 다른 카메라 10대.

- Python 3.12 표준 라이브러리만 쓴다(pip 설치 없음). Windows 우선, Linux 에서도 돈다.
- 영상은 `nvr-deps` 의 **mediamtx**(RTSP 서버) · **ffmpeg** 를 쓴다. `nvr-deps` 는 `cmake/NvrDeps.cmake` 와 같은 규칙으로
  찾는다: 환경 변수 `NVR_DEPS` → 이 폴더에서 위로 올라가며 `nvr-deps`. (Linux 에서 nvr-deps 에 없으면 `PATH` 의 것을 쓴다.)
- 실행 중에는 **재인코딩하지 않는다.** 카메라마다 다른 반복 영상(카메라 이름 · 해상도 · 코덱 · GOP 를 화면에 쓰고 움직이는
  물체 두 개와 센서 잡음이 있는 장면)을 `setup` 때 한 번 인코딩해 `nvr-deps/sim-media/` 에 두고, `up` 때는
  `ffmpeg -re -stream_loop -1 -c copy` 로 mediamtx 에 밀어 넣기만 한다(4코어 PC 에서 23개 스트림을 돌려도 CPU 가 거의 안 든다).

## 구성

| 파일 | 내용 |
|---|---|
| `onvif_sim.py` | 명령(setup · up · status · down) · 프로세스 감독(mediamtx · 송출 ffmpeg · 재시작 · 고장 주입) · 제어 API |
| `onvif_camera.py` | 카메라 한 대: 인증(WS-Security · HTTP Digest · 잠금) · SOAP 1.2 서비스 · 이벤트 · PTZ · HTTP 서버 |
| `wsdiscovery.py` | WS-Discovery Probe → ProbeMatches(유니캐스트, `--multicast` 면 멀티캐스트도) |
| `simmedia.py` | nvr-deps 찾기 · 인코더 고르기 · 반복 영상 / 스냅샷 생성 · mediamtx 설정 · 포트 오프셋 → 실제 포트 |
| `portslot.py` | 포트 슬롯 · 블록 잠금(계약 1 · 2 — `scripts/lib/NvrPortSlot.psm1` · C++ `tests/support/port_slot` 과 같은 규칙) |
| `cameras.json` | 기본 구성(카메라 10대) |
| `tests/` | 통합 시험(`test_onvif_sim.py`)과 작은 시험 구성(`cameras_test.json`, 카메라 2대) |

인코더: H.264 = `libopenh264`(없으면 `libx264`), H.265 = `libkvazaar`(없으면 `libx265`). 어느 것이든 B 프레임 없이
키프레임 간격을 GOP 로 고정한다(nvr-deps 의 ffmpeg 는 LGPL 빌드라 x264/x265 가 없다).

## 명령

```powershell
python tools/onvif-sim/onvif_sim.py setup  [--config <json>]                    # 반복 영상 · 스냅샷 생성(있으면 건너뜀)
python tools/onvif-sim/onvif_sim.py up     [--config <json>] [--cameras N] [--port-base N] [--multicast]  # 실행(Ctrl+C 로 모두 정리)
python tools/onvif-sim/onvif_sim.py status [--config <json>] [--port-base N] [--json]  # 다른 창에서 상태 보기
python tools/onvif-sim/onvif_sim.py down   [--config <json>] [--port-base N]           # 다른 창에서 내리기
```

- `--config` 를 주지 않으면 `tools/onvif-sim/cameras.json`.
- `--port-base` 는 아래 [포트](#포트-슬롯--오프셋) 의 기준 포트. `status` · `down` 에는 `up` 과 같은 값을 준다(`up` 이 처음에 알린다).
- `setup` 은 기본 구성에서 처음 한 번 수 분 걸린다(파일 이름에 인코딩 값이 모두 들어 있어, config 를 바꾸면 바뀐 것만 새로 만든다).
  `up` 은 영상이 없으면 `setup` 을 먼저 하라고 알리고 끝난다. 영상 폴더는 여러 작업 트리가 함께 쓰므로 `setup` 은
  `sim-media/setup.lock` 을 쥐고 한 번에 하나씩 돈다(뒤의 것은 기다렸다가 이미 있는 파일을 건너뛴다).
- `--cameras N` 은 앞에서부터 N대만 띄운다.
- `up` 이 끝나면(Ctrl+C · `down` · 제어 API `shutdown`) mediamtx · 송출 ffmpeg 가 모두 정리된다. Windows 에서는 `up` 프로세스를
  Job(KILL_ON_JOB_CLOSE)에 넣어, 창을 닫거나 강제 종료해도 자식이 남지 않는다. `down` 은 응답이 없으면
  `nvr-deps/sim-media/run-<제어포트>/state.json` 의 PID 를 직접 끝낸다.
- 실행 중 파일(mediamtx 설정 · 로그)은 `nvr-deps/sim-media/run-<제어포트>/`. `up` 은 그 폴더의 `up.lock` 을 쥔 채 돌아,
  같은 기준 포트로 두 번째 `up` 을 하면 첫 것의 파일을 건드리지 않고 바로 실패한다.

### 포트: 슬롯 · 오프셋

config 의 포트 값(`control_port` · `rtsp_port` · `rtp_port` · `mediamtx_api_port` · `discovery_port` · 카메라 `port`)은
**기준 포트에서의 오프셋**이다. 실제 포트 = 기준 포트 + 오프셋. 한 PC 에서 시험 · 데모 · E2E 를 여러 개 함께 돌려도
겹치지 않게, 기준 포트는 포트 슬롯(계약 1 — 슬롯 N 은 `20000 + 400N` 부터 400개, 잠금 `%LOCALAPPDATA%\nvr-dev\port-slots\`)
에서 받는다.

| 기준 포트를 정하는 순서 | |
|---|---|
| `--port-base N` | 그대로 쓴다(부모 스크립트 · 시험이 잠금을 쥐고 있다) |
| 환경 변수 `NVR_PORT_BASE` | `scripts/check.ps1` · `scripts/e2e.ps1` · `.dev/run-demo.ps1` 이 잡은 슬롯을 물려받는다 |
| 둘 다 없음(`up` 만) | 빈 슬롯(1..49)을 스스로 잠그고 `up` 이 끝날 때까지 쥔다. 잡은 기준 포트를 처음에 알린다. `status` · `down` 은 기준 포트 없이 실패한다 |

오프셋(계약 2 의 슬롯 안 표, `portslot.OFFSETS`) — 기본 구성 · 시험 구성이 같다:

| 오프셋 | 용도 | 슬롯 0(기준 20000)일 때 |
|---|---|---|
| 10 | 제어 API(`127.0.0.1`) | 20010 |
| 11 | RTSP(mediamtx) | 20011 |
| 12 · 13 | RTP · RTCP UDP(mediamtx — RTP 는 짝수여야 하므로 기준 포트는 짝수) | 20012 · 20013 |
| 14 | mediamtx API(`127.0.0.1`) | 20014 |
| 15 | WS-Discovery 유니캐스트 UDP | 20015 |
| 20 + k | 카메라 k(1부터)의 ONVIF HTTP — cam01 21 … cam10 30 | 20021 ~ 20030 |

오프셋은 슬롯의 스크립트 구역 0..99 안이어야 한다(100 이상은 시험 프로세스용 블록). 항목을 빼면 이 표의 값을 쓴다.
mediamtx 는 이 포트들만 연다 — RTMP · HLS · WebRTC · SRT · MoQ · metrics · pprof · playback 은 끈다.

기본은 `0.0.0.0` 에 묶어 다른 PC 의 NVR 도 붙을 수 있다(Windows 방화벽이 Python · mediamtx 허용을 물을 수 있다).
`bind: "127.0.0.1"` 로 바꾸면 이 PC 에서만. 응답 속 주소(XAddr · RTSP · 스냅샷)의 host 는 클라이언트가 보낸 `Host` 헤더를 쓰고,
Discovery 의 XAddrs 는 `advertise_host`(기본 `auto` = 기본 경로의 내 IP)를 쓴다 — `up --advertise-host H` 가 구성 값을 덮는다(루프백 서버의 데모 `.dev/run-demo.ps1` 은 `127.0.0.1`).

**WS-Discovery**: 기본은 유니캐스트(기준 포트 + 15)로만 Probe 를 받는다 — 3702 멀티캐스트는 기계 전체가 함께 쓰므로, 함께 도는
다른 시뮬레이터가 서로의 Probe 에 답하지 않게 한다. NVR 서버는 검색 대상(유니캐스트 targets)에 `127.0.0.1:<기준+15>` 를 준다.
다른 PC 의 NVR 이 멀티캐스트로 찾게 하려면 `up --multicast` — 그때만 239.255.255.250:3702 에도 가입한다(유니캐스트 포트도 그대로).

## 기본 카메라 10대 (`cameras.json`)

| id | 포트(오프셋) | 제조사 · 모델 | 메인 | 서브 | 3번째 | 서비스 · 특징 | 계정 |
|---|---|---|---|---|---|---|---|
| cam01 | +21 | Hanbit Optics HB-N2310 | H.264 1920×1080 25fps GOP2s 4M | H.264 640×360 15fps GOP1s | H.264 1280×720 | Media2 · 이벤트(모션 · 셀모션 · 탬퍼) · Imaging · DeviceIO · 오디오 | admin/`Cam01!pass`, viewer/`View01!pass` |
| cam02 | +22 | Daeyang Vision DV-H5520R | H.265 1080p 25fps GOP1s 3M | H.265 640×360 15fps | — | **Profile G**(Recording · Search · Replay) · 이벤트(모션 · 영역 · 선 넘기) | admin/`Dy#2026cam02` |
| cam03 | +23 | Orion Security OPZ-4030X | H.264 1080p **30fps** GOP2s 6M | H.264 640×360 15fps | — | **PTZ** · 이벤트 · 오디오 | admin/`Orion3030!`, operator/`Oper3030!` |
| cam04 | +24 | Polaris Networks PN-B720IO | H.264 1280×720 25fps **GOP3s** 2M | H.264 640×360 10fps GOP3s | — | **IO 입력 2 · 릴레이 1** · 이벤트(모션 · 디지털 입력 · 탬퍼) | admin/`Polaris_404` |
| cam05 | +25 | Vega Systems VG-8200H | H.265 1080p 20fps GOP2s 2M | **H.264** 640×360 10fps | H.265 1280×720 | **Profile G** · 이벤트 | admin/`Vega8200$` |
| cam06 | +26 | Keystone CCTV KS-D2200 | H.264 1280×720 30fps GOP1s 3M | H.264 640×360 15fps | — | **시계 +7분**(TZ UTC0, NTP 없음) | admin/`Keystone06!` |
| cam07 | +27 | Mirae Tech MT-PZ2025 | H.265 1080p 25fps GOP1s 4M | H.265 640×360 15fps | H.265 1280×720 | **PTZ** · 이벤트(모션 · 선 넘기 · 탬퍼) | admin/`Mirae2025^` |
| cam08 | +28 | Lumina LM-B1080 | H.264 1080p **15fps** GOP3s 2M | H.264 640×360 10fps GOP3s | — | **기본 비밀번호** | admin/`admin` |
| cam09 | +29 | Seoul Vision SV-E720G | H.265 1280×720 25fps GOP2s 1.5M | H.264 640×360 15fps | — | **Profile G** · IO 입력 1 · 릴레이 1 · **불안정**(90초마다 8초 끊김) | admin/`SeoulV#09` |
| cam10 | +30 | NorthStar NS-100S | H.264 1280×720 25fps GOP3s 2M | H.264 640×360 12fps | — | **Profile S 만**(Device · Media1 — 이벤트 · PTZ · Media2 · G 없음) | admin/`North100` |

H.264 6대(01 03 04 06 08 10) · H.265 4대(02 05 07 09). 메인 스트림마다 GOP 를 바꾼 영상(cam01 은 1280×720 도)을
`variants` 로 미리 만들어 두어 `SetVideoEncoderConfiguration` 이 바꿔 끼운다. 장면 · 반복 길이(30~60초) ·
MAC · 시리얼 · 펌웨어 · Scopes(location) 는 카메라마다 다르다.

RTSP 주소: `rtsp://<계정>:<비밀번호>@<호스트>:<기준+11>/camNN/main|sub|third` — mediamtx 가 **Digest 만** 받고, 카메라 계정은
자기 카메라 경로만 읽을 수 있다(URL 에 넣을 때 비밀번호의 `#` `$` `^` `!` 등은 퍼센트 인코딩 — 예 cam02 `Dy%232026cam02`). 스냅샷: `GetSnapshotUri` 가 돌려주는 `http://<호스트>:<포트>/onvif/snapshot/Profile_<스트림>.jpg`
(HTTP Digest).

### config 항목

전역: `bind` · `advertise_host` · `control_port` · `rtsp_port` · `rtp_port`(RTCP 는 +1) · `mediamtx_api_port` ·
`discovery_port`(포트는 모두 기준 포트에서의 오프셋 — 위 표) · `media_dir`(빈 값 = `nvr-deps/sim-media`) · `lockout`(`failures` 회 연속 실패 → `seconds` 초 잠금) ·
`reboot_s`(SystemReboot 흉내 시간).

카메라: `id` · `port`(오프셋, 빼면 20 + 순번) · `name` · `location` · `manufacturer` · `model` · `firmware` · `serial` · `hardware_id` · `mac` ·
`users`(`username` · `password` · `level`) · `profiles`(Scopes 의 Profile, `S` `T` `G`) ·
`services`(`media2` `events` `imaging` `ptz` `deviceio` `recording` `search` `replay` — device · media 는 항상) · `audio` ·
`io`(`inputs` · `relays`) · `clock_offset_s` · `timezone`(POSIX TZ) · `ntp` ·
`events`(`topics` · `period_s` · `probability` — `period_s` 마다 그 확률로 토픽 하나 자동 발생, 상태형은 3초 뒤 false) ·
`unstable`(`every_s` · `down_s`) · `scene`(ffmpeg lavfi 소스, 예 `testsrc2` `smptehdbars` `life` `color=c=0x203040`) ·
`loop_s` · `streams`(`name` · `codec` h264|h265 · `width` · `height` · `fps` · `gop_s` · `kbps` · `variants`).

이벤트 토픽 짧은 이름: `MotionAlarm`(tns1:VideoSource/MotionAlarm) · `CellMotion`(tns1:RuleEngine/CellMotionDetector/Motion) ·
`FieldDetector`(tns1:RuleEngine/FieldDetector/ObjectsInside) · `LineCrossed`(tns1:RuleEngine/LineDetector/Crossed) ·
`Tamper`(tns1:VideoSource/GlobalSceneChange/ImagingService) · `DigitalInput`(tns1:Device/Trigger/DigitalInput).

## ONVIF 지원 범위

SOAP 1.2(`application/soap+xml`), 응답 접두어 `tt` `tds` `trt` `tr2` `tptz` `timg` `tev` `tmd` `trc` `tse` `trp` `wsnt` `wsa`
`wstop` `tns1`. 요청은 요소의 **네임스페이스 + 로컬 이름**으로 고르므로 서비스 경로가 달라도 된다(Media1 을 device_service 로
보내도 응답). 지원하지 않는 동작 · 꺼진 서비스는 `s:Receiver / ter:ActionNotSupported`(HTTP 500).

| 서비스 | 동작 |
|---|---|
| Device | GetSystemDateAndTime(인증 없이 · 카메라 시계) · SetSystemDateAndTime(Manual 은 시계를 바꾸고, NTP 는 NTP 서버가 있으면 시계를 맞춘다) · GetNTP · SetNTP · GetDeviceInformation · GetCapabilities(Category) · GetServices(IncludeCapability) · GetServiceCapabilities · GetScopes · SetScopes(name · location) · GetHostname · GetNetworkInterfaces · GetUsers · SystemReboot |
| Media(ver10) | GetProfiles · GetProfile · GetStreamUri · GetSnapshotUri · GetVideoSources · GetVideoEncoderConfigurations · GetVideoEncoderConfiguration · GetVideoEncoderConfigurationOptions · SetVideoEncoderConfiguration · GetAudioSources · GetServiceCapabilities |
| Media2(ver20) | GetProfiles · GetStreamUri · GetSnapshotUri · GetVideoEncoderConfigurations · GetVideoEncoderConfigurationOptions · GetServiceCapabilities |
| PTZ | GetNodes · GetConfigurations · GetStatus · ContinuousMove(Timeout, 속도 1 = 초당 0.25) · AbsoluteMove · RelativeMove · Stop · GetPresets · SetPreset · GotoPreset · RemovePreset · GotoHomePosition |
| Imaging | GetImagingSettings · SetImagingSettings(범위 검사) · GetOptions |
| Events | GetEventProperties · CreatePullPointSubscription(InitialTerminationTime · TopicExpression 필터) · PullMessages(롱 폴링 · Timeout 최대 120초 · MessageLimit · 구독 유지 겸함) · Renew · Unsubscribe · SetSynchronizationPoint. 구독 직후와 SetSynchronizationPoint 때 상태형 토픽의 현재 값을 `Initialized` 로 보낸다 |
| DeviceIO | GetVideoSources · GetAudioSources · GetDigitalInputs · GetRelayOutputs · SetRelayOutputState |
| Recording · Search · Replay | GetRecordings · FindRecordings · GetRecordingSearchResults(가짜 녹화 구간 = 카메라 시계로 3일 전 ~ 지금) · EndSearch · GetReplayUri(메인 스트림 경로) |
| WS-Discovery | Probe(Types `dn:NetworkVideoTransmitter` / `tds:Device`, Scopes 접두어 일치) → 카메라마다 ProbeMatches(EPR `urn:uuid:…` · XAddrs · Scopes `onvif://www.onvif.org/name/…` `/location/…` `/hardware/…` `/Profile/Streaming` `/Profile/T` `/Profile/G` `/type/…` `/MAC/…`). 유니캐스트(기준+15)로 받고, `--multicast` 면 239.255.255.250:3702 도. 재부팅 중인 카메라는 답하지 않는다 |

**인증**: 인증 없이 되는 것은 GetSystemDateAndTime · GetServices · GetServiceCapabilities(Device) · GetCapabilities
(ONVIF Core 의 PRE_AUTH). 나머지는
- WS-Security UsernameToken — PasswordDigest(Base64(SHA1(nonce + created + password))) · PasswordText. `Created` 가 카메라
  시계 기준 ±5분 밖이면 거부. 실패하면 HTTP 400 `s:Sender / ter:NotAuthorized`.
- HTTP Digest(MD5, qop=auth) — 인증 정보가 없거나 틀리면 401 + `WWW-Authenticate: Digest …`(nonce 5분 유효, 지나면 `stale=TRUE`).
- **잠금**: 틀린 인증이 `lockout.failures`(기본 5)번 이어지면 `lockout.seconds`(기본 60)초 동안 맞는 비밀번호도 거부
  (Fault 이유 `account locked for Ns`). 성공하면 횟수가 0 으로. 인증 정보 없는 첫 요청(challenge 받기)은 세지 않는다.

## 제어 API (`http://127.0.0.1:<기준+10>`, JSON)

| 요청 | 본문 | 동작 |
|---|---|---|
| `GET /api/status` | | 전체 상태(`ready` = 모든 카메라 응답 + 멈춘 것 말고 모든 스트림 송출 중). 카메라별 시계 · 인증(실패 수 · 잠금 남은 초) · 스트림(설정값 · 쓰는 영상 · mediamtx 준비 · 읽는 세션 수 · 송출 PID) · PTZ · 릴레이 · 구독 수 |
| `GET /api/cameras` · `GET /api/cameras/<id>` | | 카메라 상태 |
| `POST /api/cameras/<id>/pause` · `resume` | `{"stream":"main"}`(없으면 전부) | 스트림 송출 멈춤/재개(경로가 사라져 읽던 세션이 끊기고 DESCRIBE 는 404) |
| `POST /api/cameras/<id>/rtp-drop` | `{"seconds":10}` | N초 동안 송출을 끊었다가 다시 |
| `POST /api/cameras/<id>/reboot` | `{"seconds":20}` | 재부팅 흉내 — HTTP(열린 연결 포함) · RTSP 모두 N초 중단, 구독 · 잠금 초기화 |
| `POST /api/cameras/<id>/clock` | `{"offset_s":420}` | 카메라 시계 오차(초) |
| `POST /api/cameras/<id>/auth-fail` | `{"enabled":true, "unlock":false}` | 모든 ONVIF 인증을 실패시킨다(실패 횟수 · 잠금에도 반영). `unlock` 은 잠금을 바로 푼다 |
| `POST /api/cameras/<id>/unstable` | `{"every_s":90,"down_s":8}` 또는 `{}` | 주기 끊김(`unstable`)을 켜거나 바꾸거나 끈다 — 끄면 진행 중인 끊김도 바로 끝난다 |
| `POST /api/cameras/<id>/auto-events` | `{"period_s":20,"probability":0.5}` 또는 `{}` | 자동 이벤트(`events.period_s` · `probability`)를 켜거나 바꾸거나 끈다 — 끄면 수동 `event` 만 남는다 |
| `POST /api/cameras/<id>/event` | `{"topic":"MotionAlarm", "state":true, "source":"DigitalInput_2"}` | 이벤트 즉시 발생. `state` 를 빼면 true 를 보내고 `duration_s`(기본 3)초 뒤 false. 토픽은 짧은 이름이나 `tns1:…` |
| `POST /api/cameras/<id>/encoder` | `{"stream":"main","gop_s":1,"kbps":2048,"width":1280,"height":720,"codec":"h264","fps":25}` | SetVideoEncoderConfiguration 과 같은 변경(일부만 줘도 된다, `gov` 로 프레임 수 지정도 됨) |
| `POST /api/shutdown` | | 시뮬레이터 종료 |

예: `curl -X POST -d "{\"seconds\":15}" http://127.0.0.1:20410/api/cameras/cam03/rtp-drop`(기준 포트 20400 일 때)

## 시험

```powershell
python -m unittest discover -s tools/onvif-sim/tests -v      # 직접
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1   # ctest 의 onvif_sim_tests 로
```

`tools/onvif-sim/CMakeLists.txt` 가 Python 3(3.10 이상)을 찾으면 `onvif_sim_tests` 로 등록한다. `tests/cameras_test.json`
(카메라 2대 · 저해상도 10초 영상 · 포트는 기본 구성과 같은 오프셋 — 시험이 `portslot.acquire_block` 으로 빈 블록(50개)을 잠가 그 첫
포트를 `--port-base` 로 주므로 ctest 병렬 실행 · 다른 작업 트리의 동시 검사와 겹치지 않는다. `NVR_PORT_BASE` 가 있으면 그 슬롯의 블록을 먼저 쓴다)
으로 setup → up 한 뒤 확인한다: 각 서비스 SOAP 응답의 필드 · 네임스페이스, Digest · UsernameToken(Digest/Text) 성공과 실패,
5회 실패 잠금과 풀림, 시계 +7분 카메라의 Created 거부와 보정 후 성공, PullPoint 롱 폴링 · 필터 · Renew · Unsubscribe,
ffprobe 로 모든 스트림 DESCRIBE(코덱 · 해상도) · 다른 카메라 비밀번호 거부, SetVideoEncoderConfiguration 으로 영상 교체,
RTP 끊기 후 읽던 세션 끊김과 복구, 멈춤/재개, SystemReboot 중 HTTP · RTSP 중단과 복구, WS-Discovery 유니캐스트(Types · Scopes
필터) · 기본 상태에서 멀티캐스트에 가입하지 않음 · 다른 기준 포트로 함께 띄운 두 번째 시뮬레이터와 서로의 Probe 에 답하지 않음,
기준 포트 없는 `status` 의 거부, `down` 뒤 mediamtx · ffmpeg · 시뮬레이터 프로세스가 남지 않음. mediamtx · ffmpeg 가 없으면 setup 이 실패해 **시험이
실패한다**(건너뛰지 않는다). 시험용 영상은 `nvr-deps/sim-media/t01_* · t02_*` 로 남아 다음 실행부터는 인코딩하지 않는다.

## NVR 서버로 조사해 보기 (PRD R5.2 10단계)

NVR 서버(`apps/nvr-server`, ONVIF 조사는 `src/onvif/probe.cpp`)가 있는 브랜치에서:

1. `python tools/onvif-sim/onvif_sim.py setup` → `python tools/onvif-sim/onvif_sim.py up` (다른 창). `up` 이 처음에 알린
   기준 포트를 아래 `<기준+N>` 에 쓴다.
2. `nvr-server --config <설정>` 으로 서버를 띄우고 `POST /api/v1/auth/login` 으로 토큰을 받는다(PRD 의 REST 계약).
3. 등록 전 조사(저장하지 않음):
   ```powershell
   curl -X POST -H "Authorization: Bearer <토큰>" -H "Content-Type: application/json" `
        -d '{"host":"127.0.0.1","port":<기준+21>,"username":"admin","password":"Cam01!pass"}' `
        http://127.0.0.1:<서버포트>/api/v1/discovery/probe
   ```
   기대: `probe_state` = `ok`, `steps` 10개가 모두 `ok`(카메라에 없는 서비스 단계는 `skipped`), `time_offset_ms` ≈ 0,
   `vendor` `Hanbit Optics` · `mac` `00:1f:54:10:00:01`, `onvif_profiles` `["S","T"]`, `media_profiles` 3개(1920×1080 ·
   640×360 · 1280×720, `rtsp_uri` = `rtsp://127.0.0.1:<기준+11>/cam01/…`), `record_profile` = `Profile_main`,
   `live_profile` = `Profile_third`(너비 ≤ 1280 중 최대), `capabilities.events.topics` 3개.
4. 다른 카메라도 해 본다: cam06(+26)은 `time_offset_ms` ≈ +420000 인데도 인증이 성공해야 하고(Created 보정),
   cam10(+30)은 Media2 가 없어 Media1 로 프로파일을 얻고 PTZ · Imaging · 이벤트 · IO 단계가 `skipped`, cam02 · cam05 · cam09 는
   `onvif_profiles` 에 `G` 와 `capabilities.recording.edge_backfill = true`, cam03 · cam07 은 `capabilities.ptz.supported = true`.
5. Discovery: 서버 검색 대상(유니캐스트 targets)에 `127.0.0.1:<기준+15>` 를 주고(또는 `up --multicast` 로 띄우고)
   `POST /api/v1/discovery/scan` → `GET /api/v1/discovery/<scan_id>` 에 10대(EPR `urn:uuid:…`, XAddrs 포트 기준+21 ~ 기준+30).
   검색이 안 되는 환경이면 3단계처럼 host · port 로 직접 조사한다.
6. 장애 대응: 제어 API 로 `rtp-drop` · `reboot` · `auth-fail` 을 주고 서버의 재연결 · 인증 실패 시 재시도 멈춤(R3.4-5)을 본다.
   cam09 는 90초마다 스스로 8초 끊긴다.

## 알려진 한계(실제 카메라와 다른 점)

- 영상은 미리 만든 반복 영상이다. 반복 경계에서 장면이 처음으로 튀고, 타임스탬프는 ffmpeg 가 이어 붙인다.
  오디오 트랙은 없다(GetAudioSources 는 `audio: true` 인 카메라에서 소스를 하나 보고할 뿐).
- `SetVideoEncoderConfiguration` 은 요청 값을 그대로 기록해 보고하지만, 실제 송출은 미리 만든 `variants` 중 가장 가까운
  영상(코덱 → 해상도 → GOP → fps → 비트레이트 순)이다. 지원 해상도 · 코덱은 variants 에 있는 것만이고 fps · 비트레이트는
  바꿔도 영상은 그대로다. 바뀌면 그 스트림 송출을 다시 시작하므로 읽던 세션이 끊긴다.
- Media1 스키마에 H.265 표현이 없어 H.265 인코더도 `Encoding` 에 `H265` 를 싣고(많은 실제 카메라와 같다) GOP 는 Media2 에만
  나온다. Media1 `GetVideoEncoderConfigurationOptions` 는 H.264 범위만 싣는다.
- RTSP 는 mediamtx 가 대신한다: 카메라마다 RTSP 포트가 따로 있지 않고(모두 기준+11, 경로로 구분), 인증 잠금 · 강제 인증 실패 ·
  시계 오차는 ONVIF(HTTP)에만 적용된다. 인증 실패 시 mediamtx 가 몇 초 늦게 응답한다. RTP 멀티캐스트 · RTSP over HTTP 없음.
- "RTP 끊기" 는 송출을 멈추는 것으로 흉내낸다 — mediamtx 가 읽던 세션을 바로 닫으므로, 세션은 살아 있는데 RTP 만 안 오는
  상황(타임아웃 감지 시험)은 만들 수 없다.
- WS-Discovery 는 한 소켓이 모든 카메라를 대신 응답하므로 응답 IP 가 모두 같다(EPR 로 구분). Hello · Bye 는 보내지 않는다.
  `--multicast` 의 3702 소켓은 Windows 의 Function Discovery 등과 함께 쓰도록 연다(SO_REUSEADDR) — 그래서 3702 로 보낸
  **유니캐스트** Probe 는 어느 쪽이 받을지 보장되지 않는다. 유니캐스트는 슬롯 포트(기준+15)로 보낸다.
- 사용자 등급(Administrator/Operator/User)별 권한은 검사하지 않는다. TLS · WS-BaseNotification(Notify 푸시) · Analytics ·
  Profile M 메타데이터 · Recording 의 실제 녹화 데이터(FindEvents 등)는 없다.
- 장치 상태(PTZ 위치 · 프리셋 · 영상 설정 · 시계 · 인코더 설정)는 메모리에만 있어 `up` 을 다시 하면 config 값으로 돌아간다
  (재부팅 흉내에서는 남는다).
