# PLAN — c05 (c) onvif-sim 슬롯 포트 · 유니캐스트 검색 (계약 4)

## 목표
onvif-sim 을 포트 슬롯 규칙(계약 1 · 2)에 맞춘다: `--port-base` · `NVR_PORT_BASE` · 스스로 슬롯 잡기(쥔 채 실행) · `--multicast`,
config 포트 = 슬롯 오프셋, WS-Discovery 는 기본 유니캐스트(기준+15)만, mediamtx 수신은 모두 슬롯 포트 또는 끔, 공유 파일
(영상 캐시 · run 폴더) 동시 실행 안전, 시험은 portslot 블록으로, README 갱신. portslot.py · tests/test_portslot.py 는 c02 것 — 안 고침.
완료 조건: check.ps1 종료 코드 0 + onvif_sim 시험을 서로 다른 셸 2개에서 동시에 돌려 둘 다 통과.

## 진행
- [x] `simmedia.py`: `PORT_KEYS` · `apply_port_base(cfg, base)`(오프셋 0..99 검사 · RTP 짝수 검사 · 빠진 항목은 `portslot.OFFSETS`),
      setup 을 `sim-media/setup.lock` 으로 한 번에 하나씩(잠금 뒤 남은 `*.tmp` 정리, 본문은 `_encode_all` 로 옮김),
      mediamtx 설정에 "모든 수신 = 슬롯 포트 또는 끔" 주석(설정 자체는 이미 rtmp · hls · webrtc · srt · moq · metrics · pprof · playback 꺼짐).
- [x] `wsdiscovery.py`: 기본은 유니캐스트 소켓 하나(SO_REUSEADDR 없음). `multicast=True` 일 때만 3702 소켓(SO_REUSEADDR)을 더 열어
      239.255.255.250 가입. select 로 두 소켓을 받고 받은 소켓으로 답한다.
- [x] `onvif_sim.py`: `--port-base` · `--multicast`. `port_base()` = `--port-base` → `NVR_PORT_BASE` → (up 만) `portslot.acquire_slot()`
      잠금을 전역 `_slot_lock` 에 쥐고 NVR_PORT_BASE · NVR_PORT_SLOT 을 자식에 물려줌. status/down 은 기준 포트 없으면 종료 코드 2.
      up 은 `run-<제어포트>/up.lock` 을 쥔 채 돈다. status 에 `discovery_port` · `discovery_multicast`.
- [x] `cameras.json`: control 10 · rtsp 11 · rtp 12 · mediamtx api 14 · discovery 15 · cam01..cam10 = 21..30.
      `tests/cameras_test.json`: 같은 오프셋, t01 21 · t02 22.
- [x] `tests/test_onvif_sim.py`: 임시 구성 · `assign_ports`(bind 0) · 3회 재시도 제거. `take_block()` 이 `portslot.acquire_block` 으로
      블록을 잠그고(쓸 포트가 모두 bind 되는 블록만) 그 첫 포트를 `--port-base` 로. 새 시험 3개:
      `test_discovery_no_multicast_by_default`(status 값 + 멀티캐스트 Probe 에 우리 XAddrs 응답 없음),
      `test_discovery_two_sims_isolated`(다른 블록으로 두 번째 sim(카메라 1대) → 각자 자기 Probe 에만 답함),
      `test_status_needs_port_base`(기준 포트 없는 status 는 2, 있으면 0). `test_discovery_unicast` 는 discovery_port = 기준+15 도 확인.
- [x] `CMakeLists.txt` 주석 · `README.md`(포트: 슬롯 · 오프셋 절, 명령 · 카메라 표 포트 열(+21..+30) · 제어 API · 조사 예 · 한계 · 시험 설명).
- [x] DECISIONS.md(6건).
- [x] check.ps1 종료 코드 0 — 아래 "검증" 참고.

## 검증(이 세션에서 돌린 명령과 결과)
- `python -m unittest discover -s tools/onvif-sim/tests` (worktree 루트) → `Ran 36 tests in 90.668s OK`.
- 동시 실행: Bash 도구(백그라운드)와 PowerShell 도구에서 같은 명령을 동시에 → Bash `exit1=0 Ran 36 tests in 100.922s OK`,
  PowerShell `exit2=0 Ran 36 tests in 103.461s OK`. (그 전 시도에서도 bash 쪽 `Ran 36 tests in 74.571s OK`.)
- 동시 실행 중 mediamtx 가 연 포트(Get-NetTCPConnection/Get-NetUDPEndpoint -OwningProcess) → 127.0.0.1 의 20111 · 20112 · 20113 · 20114 뿐
  (블록 기준 20100 + rtsp 11 · rtp 12 · rtcp 13 · api 14). 기본 포트(8554 · 9997 등)는 열지 않음.
- 손 확인: `NVR_PORT_BASE` 없이 `onvif_sim.py up --config tests/cameras_test.json --cameras 1 --multicast` →
  "포트 슬롯 1(기준 포트 20400)을 잡았다", "WS-Discovery 유니캐스트 UDP 20415 + 멀티캐스트 3702", `status --port-base 20400` →
  "Discovery 켜짐(UDP :20415 + 멀티캐스트)", `down --port-base 20400` → 정리 끝.
  (이때 생긴 `C:\workspace_cpp\nvr-deps\sim-media\run-20410` 폴더는 worktree 밖이라 지우지 않았다 — 비어 있는 실행 기록일 뿐.)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, "100% tests passed, 0 tests failed out of 999"
  (onvif_sim_tests Passed 74.56 sec). 1004건과 999건의 차이는 원래 Disabled 로 표시된 시험(KeysChild.* 등)이다.

## 다른 카드에 넘길 것(쓰기 범위 밖)
- `.dev/run-demo.ps1`: `$simCfg.control_port` · `rtsp_port` · 카메라 `port` 를 절대 포트로 읽는다 → 이제 오프셋이므로
  `NVR_PORT_BASE + 오프셋` 으로 계산하고, sim 을 띄울 때 NVR_PORT_BASE 를 물려주거나 `--port-base` 를 준다.
  status/down 호출에도 같은 기준을 준다. 문서 `.dev/README-demo.md` · 루트 README 의 18081~ · 18554 · 18000 · 3702 표기도.
- `scripts/e2e.ps1` · 클라이언트 e2e 시나리오가 sim 포트를 쓴다면 같은 방식. 서버 검색 대상(c07 의 유니캐스트 targets)은 `127.0.0.1:<기준+15>`.

## 새로 온 사람을 위한 맥락
- 코드: `tools/onvif-sim/` — `onvif_sim.py`(명령 · 감독), `simmedia.py`(deps · 영상 · mediamtx 설정 · 포트 오프셋), `wsdiscovery.py`,
  `portslot.py`(c02, 잠금 규칙 — 고치지 않음). 시험은 ctest `onvif_sim_tests`(= `python -m unittest discover -s tools/onvif-sim/tests`,
  test_portslot.py 포함). nvr-deps 는 `C:\workspace_cpp\nvr-deps`(위 폴더로 올라가며 찾음).
- 잠금 폴더: `%LOCALAPPDATA%\nvr-dev\port-slots\`. 시험은 블록 잠금(slot-NN-block-B.lock)만, 인자 없는 `up` 은 슬롯 잠금(1..49).
