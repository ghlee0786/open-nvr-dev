# 결정 기록 — c05 (c) onvif-sim 슬롯 포트 · 유니캐스트 검색

## 1. config 의 포트를 오프셋으로 바꾸는 모양
- options: (a) 같은 키(`control_port` · `rtsp_port` · … · 카메라 `port`)에 값만 오프셋으로 · (b) 새 키(`control_offset` 등)를 만들고 옛 키는 절대 포트로 남김 · (c) 값이 100 미만이면 오프셋, 아니면 절대 포트로 해석
- chosen: (a). 실제 포트 = 기준 포트 + 오프셋을 `simmedia.apply_port_base(cfg, base)` 한 곳에서 계산해 cfg 를 그대로 고친다(나머지 코드는 손대지 않음). 항목이 빠지면 `portslot.OFFSETS`(계약 2 표)의 값을 쓴다. 오프셋이 0..99 밖이면 오류.
- why: 목표 문구("포트를 슬롯 오프셋으로")에 가장 가깝고, (c) 처럼 값 크기로 뜻이 바뀌는 애매함이 없다. pattern: follow-recommended · reuse(계약 2 표를 그대로 기본값으로).
- effect: `.dev/run-demo.ps1` 은 지금 `$simCfg.control_port` · `rtsp_port` 를 절대 포트로 읽는다 — run-demo 카드가 `NVR_PORT_BASE + 오프셋`(또는 계약 2 표 값)으로 바꿔야 한다(이 카드의 쓰기 범위 밖). 바꾸려면 `apply_port_base` 만 고치면 된다.

## 2. 기준 포트 없이 `status` · `down` 을 부르면
- options: (a) 오류(어떤 기준 포트를 줄지 알림) · (b) 슬롯 0 으로 가정 · (c) sim-media/run-* 을 뒤져 살아 있는 것을 고름
- chosen: (a) — 종료 코드 2, "`--port-base` 로 주거나 NVR_PORT_BASE 를 둔다". `up` 은 스스로 잡은 기준 포트를 처음에 로그로 알린다.
- why: (b) · (c) 는 동시에 도는 남의 시뮬레이터를 내릴 수 있다(격리 목적에 어긋남). pattern: follow-recommended.
- effect: 손으로 쓸 때는 `--port-base` 를 함께 준다. 스크립트는 NVR_PORT_BASE 를 물려주므로 영향 없음.

## 3. 공유 영상 캐시(nvr-deps/sim-media)의 동시 setup
- options: (a) `sim-media/setup.lock` 을 쥐고 setup 을 한 번에 하나씩(뒤의 것은 0.5초 간격으로 기다림) · (b) 각자 인코딩하고 os.replace 실패만 무시
- chosen: (a). 잠금을 쥔 뒤 끊긴 setup 이 남긴 `*.tmp` 도 지운다. 잠금은 portslot.try_lock(같은 배타 열기 규칙)을 그대로 쓴다.
- why: 첫 실행에 두 검사가 같은 영상을 동시에 인코딩하면 CPU 를 두 배로 쓰고, Windows 에서는 읽는 중인 파일 위로 os.replace 가 실패할 수 있다. pattern: reuse · speed.
- effect: 동시에 처음 setup 하면 뒤의 것이 앞의 것이 끝날 때까지 기다린다(이미 있으면 바로 끝남).

## 4. 실행 폴더(run-<제어 포트>) 보호
- options: (a) up 이 `run-<제어포트>/up.lock` 을 쥐고, 못 쥐면 아무것도 쓰지 않고 실패 · (b) 폴더 이름에 pid 를 넣음
- chosen: (a)
- why: (b) 는 `down` 이 state.json 을 찾지 못한다. 예전에는 같은 포트로 두 번째 up 이 실패하면서 첫 것의 state.json 을 지웠다. pattern: follow-recommended.
- effect: 같은 기준 포트로 두 번째 up 은 "다른 시뮬레이터가 쓰고 있다" 로 바로 끝난다.

## 5. 시험의 포트 잡기와 재시도
- options: (a) `portslot.acquire_block` 으로 블록을 쥐고, 쓸 포트가 모두 bind 되는 블록만 쓴 뒤 재시도 없이 띄움 · (b) 예전처럼 띄우기 실패 때 3번 다시 띄움
- chosen: (a) — 블록 잠금이 같은 규칙을 따르는 모든 프로세스와의 경쟁을 없애므로 재시도 고리를 지웠다. 블록 밖 프로그램이 쓰는 포트는 bind 확인으로 건너뛴다.
- why: 목표가 "고정 포트 대신 acquire_block 의 블록 기준을 --port-base 로". 재시도는 bind(0)→닫기 경쟁 때문에 있던 것. pattern: reuse.
- effect: 블록 고르기는 NVR_PORT_BASE 가 슬롯 정렬이면 그 슬롯 블록부터(계약 1). `portslot._aligned_slot` · `_bindable` 을 시험에서 쓴다(portslot.py 는 고치지 않는다는 조건이라 공개 이름을 더하지 않았다).

## 6. `--multicast` 의 소켓 구성
- options: (a) 유니캐스트 슬롯 포트 소켓 + 3702 멀티캐스트 소켓 두 개를 select 로 · (b) --multicast 면 3702 하나만
- chosen: (a). 유니캐스트 소켓은 SO_REUSEADDR 없이(슬롯 포트를 남과 나눠 받지 않음), 3702 소켓은 Function Discovery 와 함께 쓰도록 SO_REUSEADDR.
- why: 서버의 유니캐스트 targets(c07)는 --multicast 여부와 무관하게 기준+15 로 보낸다. pattern: broad.
- effect: status 에 `discovery_port` · `discovery_multicast` 를 더했다.
