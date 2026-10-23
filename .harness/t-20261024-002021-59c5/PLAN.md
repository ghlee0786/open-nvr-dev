# PLAN — ONVIF 더미 카메라 시뮬레이터(tools/onvif-sim)

## 목표
실제 카메라 없이 NVR 서버의 Discovery · 기능 조사(R5) · RTSP 수집(R3) · 녹화 · 이벤트 · PTZ · 장애 대응 · 스트림 사다리(R20)를
시험할 수 있게 tools/onvif-sim/ 에 ONVIF 카메라 시뮬레이터(기본 10대)를 만든다. Python 3.12 표준 라이브러리만.
이 작업은 tools/onvif-sim/ 만 바꾼다(서버 코드는 고치지 않는다).

## 진행
- [x] simmedia.py — nvr-deps 찾기 · 인코더 고르기 · 반복 영상/스냅샷 생성 · mediamtx 설정
- [x] onvif_camera.py — 카메라 상태 · 인증(UsernameToken · Digest · 잠금) · SOAP 서비스 전부 · 이벤트 · PTZ · HTTP 서버
- [x] wsdiscovery.py — WS-Discovery 응답(멀티캐스트 + 유니캐스트)
- [x] onvif_sim.py — CLI(setup/up/status/down) · 감독 루프(송출 재시작 · 불안정 · 재부팅) · 제어 API · Windows Job
- [x] cameras.json(10대) · tests/cameras_test.json(2대)
- [x] tests/test_onvif_sim.py(23개) · CMakeLists.txt(ctest onvif_sim_tests)
- [x] README.md
- [x] 기본 10대 setup · up 확인
- [x] scripts/check.ps1 통과
- [x] tools/onvif-sim/.gitignore(__pycache__) — 루트 .gitignore 는 이 작업 경로 밖

## 코드 지도(새로 온 사람용)
- `tools/onvif-sim/onvif_sim.py` — 진입점. `Sim` 이 mediamtx · 송출 ffmpeg(스트림당 1개, `-re -stream_loop -1 -c copy`) ·
  카메라 HTTP 서버 · 제어 API(127.0.0.1:control_port) · Discovery 를 띄우고, `_supervise`(0.3초 주기)가
  원하는 상태(재부팅 · 끊김 · 멈춤 · 불안정 · 자동 이벤트)에 맞춰 프로세스를 켜고 끈다. 상태 파일 `run-<포트>/state.json`.
- `onvif_camera.py` — `Camera` 하나 = 카메라 한 대. `@op(서비스, 동작)` 표(OPS)로 요청 요소의 (네임스페이스, 로컬 이름)에
  처리 함수를 묶는다. 응답 XML 은 문자열로 만든다(접두어 유지). `check_auth` 가 WS-Security · Digest · 잠금 · 시계 오차를 본다.
- `simmedia.py` — `media_file()` 이 인코딩 값을 모두 넣은 파일 이름을 만든다(구성이 바뀌면 setup 이 새로 만든다).
- NVR 서버 ONVIF 클라이언트(응답 형식을 맞춘 대상)는 이 브랜치에 없고 factory 브랜치
  `harness/factory/f-20261023-213639-5880` 의 apps/nvr-server/src/onvif(probe.cpp · parsers.cpp · soap.cpp).

## 사전 조사(확인한 사실)
- nvr-deps = D:/workspace_cpp/nvr-deps: mediamtx v1.21.2, ffmpeg 8.1(LGPL 빌드: libx264/libx265 없음 →
  H.264 = libopenh264, H.265 = libkvazaar).
- kvazaar 기본 preset 은 B 프레임 · GOP 64 · -b:v 무시 → `gop=0,bipred=0,period=<프레임>,bitrate=<bps>`.
- 단순 장면은 비트레이트가 목표의 2% 밖에 안 나와 noise 필터(센서 잡음)를 더하면 목표 근처가 된다.
- mediamtx: 같은 사용자 이름(admin)에 비밀번호가 다른 항목 여럿을 두어도 Digest 가 경로별로 맞게 동작한다.
  송출(ffmpeg)이 끊기면 그 경로의 읽는 세션도 닫힌다. 인증 실패 응답은 약 3초 늦게 온다.
- 개발 중 PC CPU 가 다른 작업 빌드로 100% 라 ffmpeg 한 번 실행에 4~7초, mediamtx 시작에 3~10초 걸렸다 →
  mediamtx 시작 대기 30초, ctest TIMEOUT 900.
- curl --digest 처럼 본문 없이 먼저 보내는 클라이언트가 있어, 본문을 못 읽고 Authorization 도 없으면 401 challenge 를 준다.

## 검증(명령과 결과)
- `python onvif_sim.py setup --config tests/cameras_test.json` → 12개 파일 생성(53초, CPU 100% 상황).
- `cd tools/onvif-sim/tests; python -m unittest test_onvif_sim -v` → **Ran 23 tests, OK**(126초).
  처음엔 3개 실패: ① status `ready` 가 끊김 · 재부팅 중인 스트림을 빼고 계산 → 준비 판정을 "멈춤(pause) 말고 모두 송출 중"으로
  고침 ② 송출 재시작 직후 404 → 시험이 성공할 때까지 몇 번 DESCRIBE ③ (①의 결과) — 고친 뒤 모두 통과.
- 수동: curl 로 GetSystemDateAndTime(t02 시계 +7분 확인) · Digest GetDeviceInformation · Profile S 카메라 PTZ →
  ActionNotSupported(500), ffprobe 로 H.265 DESCRIBE.

- `python onvif_sim.py setup`(기본 10대) → 68개 파일 생성(630초, CPU 100% 상황), nvr-deps/sim-media.
- 10대 `up`(bind 를 127.0.0.1 로 바꾼 임시 사본 — 방화벽 창을 피하려고) → `status` 준비 됨, 23개 스트림 모두 ffprobe
  DESCRIBE 성공(코덱 · 해상도 · fps 가 표와 같음). 실행 중 25개 프로세스 CPU 10초에 1.34 CPU초 · RAM 약 507MB.
  cam01 구독 70초 동안 자동 이벤트(MotionAlarm true→3초 뒤 false, 탬퍼 true→false) 수신, cam09 90초마다 "8초 끊김" 로그.
  `down` 뒤 남은 프로세스 없음.
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0,
  `onvif_sim_tests ... Passed 61.86 sec`, `Smoke.ToolchainWorks Passed`, 100% tests passed(2개).

## 남은 일
- 없음. 실제 NVR 서버로 조사해 보는 확인은 서버가 이 브랜치에 없어 README "NVR 서버로 조사해 보기" 절차로만 남겼다.
