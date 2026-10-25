# PLAN — 동시 검사에서 흔들리는 서버 시험 2개(t-20261026-051941-fcfd)

## 목표
검사 동시 실행(serial_checks: false) 뒤 서버 factory 두 곳(srv-cluster3 f-20261026-022137-8aaa · srv-camera3 f-20261026-022142-892b)의
합류 검사에서 `ValidateSetup.AllValidIsZero` · `RtspClientClose.StopGivesNoCallbacksAndConnectFailureIsNetwork` 가 함께 실패해
카드가 재시도된다(04:01 · 04:24 · 04:54 · 05:13 — 네 번 모두 두 시험이 같이). 원인을 찾아 포트 슬롯 · 조건 대기 · 주입 가능한
환경으로 고친다. 시험은 지우거나 약하게 하지 않는다.
- 증명: `scripts/check-parallel.ps1 -Slots 3 -Rounds 5` 로 두 시험이 든 묶음(라벨 net)을 돌려 실패 0
- 완료: `scripts/check.ps1` 종료 코드 0 + 증명

## 진행
- [x] 실패 기록 · 통합 worktree 의 `LastTestsFailed.log` 확인(출력 본문은 남지 않았다 — LastTest.log 는 다음 검사가 비웠다)
- [x] 원인 확인(아래 "발견")
- [x] 임시 잠금 폴더로 실제 포트를 bind 하는 시험 격리(C++ · 파이썬)
- [x] RtspClientClose 의 죽은 포트를 bind 로 쥐고 연결 제한을 넉넉히
- [x] ValidateSetup* · support 시험을 net 묶음에 넣음(check-parallel 이 두 시험을 함께 돌린다)
- [x] 고친 시험 단독 실행 · 슬롯 3 강제 실행 · 전체 check.ps1
- [x] 증명 check-parallel 슬롯 3 × 5회 실패 0
- [ ] check.ps1 종료 코드 0 — 무관한 클라이언트 5건(기존 실패) 때문에 아직 8(아래 "남은 일")

## 발견 — 원인
1. **두 factory 의 통합 브랜치는 옛 main(4ced426, 02:18)을 기준으로 한다.** 포트 할당기의 0.0.0.0 bind 확인
   (`apps/nvr-server/tests/support/port_slot.cpp` 의 `bindable`)은 그 뒤 f23e9a6(03:24, t-20261026-013547-15c8)에서 main 에
   들어갔다. 옛 할당기는 127.0.0.1 TCP · UDP bind 만 보았다.
2. **이 PC 의 상주 프로그램 `I3GProc`(pid 23700, 01:30 부터)이 `0.0.0.0:21300` 에서 듣는다.** 21300 = 슬롯 3 블록 0 의 첫 포트
   (20000 + 400×3 + 100). Windows 는 0.0.0.0:P 에서 누가 듣고 있어도 127.0.0.1:P bind 를 허락하고, 127.0.0.1:P 연결은 그 프로그램에
   닿는다 — 직접 확인: `127.0.0.1:21300 bind OK` · `0.0.0.0 bind fail(WSAEADDRINUSE)` · `connect 127.0.0.1:21300 SUCCEEDED`.
3. 그래서 검사가 **슬롯 3** 을 잡고(검사 동시 실행으로 슬롯 1 · 2 가 이미 쓰이면 그렇게 된다) 시험 프로세스가 블록 (3,0) 을 받으면
   첫 `allocatePort()` 가 21300 을 내준다:
   - `ValidateSetup.AllValidIsZero`: 픽스처의 첫 포트(ApiPort)가 21300 → `--validate-setup` 의 0.0.0.0 bind 확인이 실패 → "이미 다른
     프로그램이 쓰고 있습니다" error → 종료 코드 1.
   - `RtspClientClose…IsNetwork`: '아무도 듣지 않는 포트' 가 21300 → 연결이 I3GProc 에 닿아 network 실패가 나지 않는다.
   두 시험이 늘 같이 깨지고, 직렬 검사(슬롯 1)와 main 단독 검사에서는 통과한 이유다. **main 은 1 로 이미 고쳐져 있다** — factory 가
   main 을 들이면 사라진다. 이 작업은 남은 틈을 막는다.
4. 남은 틈 ① **임시 잠금 폴더로 실제 포트를 bind 하는 시험**: `port_slot_test.cpp`(슬롯 0 블록 0 · 1, 슬롯 49 블록 전부)와
   `test_portslot.py`(같은 블록), `test_support_test.cpp` 의 `ChildProcessesOfDifferentExesGetDisjointPortsInSlot`(부모가 블록 하나만
   쥐고 자식이 그 슬롯의 블록 넷까지 씀). 실제 잠금 폴더는 그 블록이 비었다고 보므로, 동시에 도는 다른 검사의 시험 프로세스(자기
   슬롯 블록 6개가 차면 슬롯 0 블록 0 부터 넘어온다 — ctest -j 16 이면 흔하다)가 같은 포트를 받아 bind 가 부딪칠 수 있다(ValidateSetup
   의 '이미 쓰는 포트' 오판과 같은 꼴).
5. 남은 틈 ② **연결 거부 시간**: Windows 는 RST 를 받아도 SYN 을 두 번 더 보낸 뒤 약 2초 만에 거부를 알린다(측정 2.03 · 2.5 초).
   부하로 5초 기본 연결 제한을 넘기면 `timeout` 으로 분류된다.
6. 확인한 다른 후보: 디스크 여유(C: 123 GB, 낮은 디스크 이벤트 2013 없음) — 아님. 동적 포트(49152~) · 제외 범위는 슬롯 범위(20000~39999)
   밖. 슬롯 범위 안의 다른 리스너(StreamDock · Code · AnySign · CrossEX · innorixas · docker)는 모두 지금 할당기의 bind 확인에 걸린다.

## 바꾼 것(코드 위치)
- `apps/nvr-server/tests/support/port_slot.{h,cpp}`: `tryReserveBlocks`(블록 잠금을 전부 아니면 하나도) · `reserveBlocks`(될 때까지
  200 ms 간격 조건 대기, 시간 상한 뒤 runtime_error).
- `apps/nvr-server/tests/support/port_slot_test.cpp`: `holdRealTestBlocks()` — 실제 포트를 bind 하는 7개 시험의 첫 줄에서 실제 잠금
  폴더의 슬롯 0 블록 0 · 1 과 슬롯 49 블록 0~5 를 쥔다(NVR_DEV_LOCK_DIR 를 바꾸기 전에).
- `apps/nvr-server/tests/support/test_support_test.cpp`: ChildProcesses 시험이 블록 여섯이 모두 빈 슬롯(49 부터 아래로)을 통째로 쥐고
  그 슬롯을 자식에게 물려준다.
- `tools/onvif-sim/tests/test_portslot.py`: `hold_real_test_blocks()`(같은 블록 · 같은 규칙) — 포트를 bind 하는 7개 시험의 첫 줄.
- `apps/nvr-server/tests/rtsp/rtsp_client_test.cpp`: 죽은 포트를 0.0.0.0 에 bind 만 해 쥐고(listen 없음 → 거부가 확실, 방화벽 창 없음)
  `connect_timeout_ms = 30000`, 대기 60초. 판정(network · TcpConnect 실패)은 그대로.
- `apps/nvr-server/CMakeLists.txt`: `nvr_server_test(_executable)` 에 `NET <gtest 필터>`(그 시험만 라벨 net, SERIAL 과 같은 필터 분리).
- `apps/nvr-server/tests/app/CMakeLists.txt`: `NET "ValidateSetup*"`. `apps/nvr-server/tests/support/CMakeLists.txt`: 폴더 라벨 net.
- `scripts/check-parallel.ps1`: 머리말의 묶음 목록.

## 검증(이 세션에서 돌린 명령과 결과)
- 기준선(변경 전) `scripts/check.ps1`: `99% tests passed, 5 tests failed out of 1753`, exit 8 — AppTest.EndToEndLiveLayoutAndFailover ·
  MediaTypes.MetaTypesThroughQVariant · S6Fidelity.GrabSearchAndEvidence · LiveGrab.States · LiveHandlersWithLogin.ControlLockDimsControlsAndRestores.
  이 5건은 클라이언트 묶음 뒤 main 에 이미 있던 실패(.dev/failure-log.md 04:4x 줄, 고치는 작업 t-20261026-044818-31e8) — 이 작업과 무관.
- 변경 전 재현 시도: 두 시험을 4개씩 `--gtest_repeat` 로 전체 검사와 겹쳐 돌림 → 실패 0. 전체 묶음 2개를 슬롯 둘로 동시에 → 두 시험 통과
  (같은 빌드 폴더를 둘이 써서 supply_chain · cert.classify 가 산출물을 두고 다툰 것은 이 방법의 부작용). → 재현은 안 되고, 통합 브랜치
  기준 확인(git log · diff 4ced426..b049e31)과 21300 실험으로 원인을 확정.
- 고친 시험: `ctest -R "PortSlot|PortAllocator|AllocatePort|RtspClientClose|ValidateSetup" -j 8` → `100% tests passed, 0 tests failed out of 31`.
  `python -m unittest discover -s tools/onvif-sim/tests -p test_portslot.py -v` → `Ran 11 tests … OK`.
- 슬롯 3 강제(`NVR_PORT_BASE=21200`, I3GProc 가 0.0.0.0:21300 에서 듣는 중): AllValidIsZero OK(26 ms) · StopGivesNoCallbacks… OK(2530 ms).
- `ctest -N -L net`: ValidateSetup* 14개 · PortSlot · PortAllocator · AllocatePort · RtspClientClose 가 묶음에 든다(246개). ValidateSetup 밖의
  app 시험(Watchdog 등)은 묶음 밖.
- 변경 뒤 `scripts/check.ps1`: `99% tests passed, 5 tests failed out of 1753`, exit 8 — 기준선과 같은 5건뿐. 고친 시험은 모두 통과
  (AllValidIsZero 0.54 s · StopGivesNoCallbacks 2.60 s · ChildProcesses 8.17 s · onvif_sim_tests 75 s).
- 증명 `scripts/check-parallel.ps1 -Slots 3 -Rounds 5`: 실패 0(아래 "증명 결과").

## 증명 결과
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check-parallel.ps1 -Slots 3 -Rounds 5` → 슬롯 5 · 7 · 8, 슬롯마다 `ctest -j 5 -L net`,
  회차 1~5 × 슬롯 3 개 모두 `종료 0 · 100% tests passed, 0 tests failed out of 239`, 마지막 줄 `check-parallel: 5 회차 × 슬롯 3 개 모두 통과`, exit 0.
  묶음에는 두 시험(ValidateSetup.AllValidIsZero · RtspClientClose.StopGivesNoCallbacksAndConnectFailureIsNetwork)과 이번에 격리한
  PortSlot · PortAllocator · AllocatePort 시험, onvif_sim_tests(test_portslot.py 포함)가 함께 든다. 로그: `data/check-parallel/slot-NN/round-<R>.log`.
- 같은 시간에 부하 · 교차 충돌을 더하려고 슬롯 9 에서 전체 묶음을 `ctest -j 16 -LE perf -E "supply_chain|cert\.|^S6|Grab|AppTest|LiveHandlers|MediaTypes"`
  (같은 빌드 폴더의 산출물을 다투는 시험과 무관한 기존 실패 5건 제외)로 함께 돌림 → `100% tests passed, 0 tests failed out of 1698`.

## 남은 일
- `scripts/check.ps1` 종료 코드 0 은 위 클라이언트 5건(무관, 다른 작업이 고침)이 main 에 고쳐져야 된다.
- srv-camera3 · srv-cluster3 통합 브랜치는 main(f23e9a6 이후)을 들여야 흔들림이 사라진다 — 이 작업만으로는 그 브랜치가 바뀌지 않는다.
- srv-camera3 의 N3 카드(74e0eaf)는 같은 시험을 `…ConnectRefusedIsSessionLimit` 으로 바꾸고 연결 거부를 session_limit 으로 분류한다 —
  합칠 때 이 파일(rtsp_client_test.cpp)의 같은 블록이 충돌한다. 그쪽 판정에 맞춰 hold · connect_timeout_ms 를 남기면 된다.
- `.dev/failure-log.md` 의 해당 줄 "원인" 칸은 main 에서 고친다(DECISIONS 5).
