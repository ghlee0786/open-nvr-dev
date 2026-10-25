# PLAN — t-20261026-013547-15c8 · factory f-20261025-152126-deaa 카드 c09(ctest 병렬 · 포트 격리 증명)

계약 원문: `.git/harness/factory/f-20261025-152126-deaa/run.json` 의 `plan.contracts` "## 8. ctest 병렬(c09)" —
check.ps1 은 슬롯 하나를 잡고 ctest 를 `-j <NVR_CTEST_JOBS, 기본 max(2, 논리 CPU/2)>` 로 돌린다. 성능 · 시간 측정 · 전역 자원 시험은 RUN_SERIAL.
포트 슬롯 규칙(계약 1 · 2 · 3)은 같은 파일. 헬퍼: scripts/lib/NvrPortSlot.psm1 · apps/nvr-server/tests/support/port_slot.{h,cpp} · tools/onvif-sim/portslot.py.

## 목표(모두 끝남)
1. scripts/check.ps1 의 ctest 병렬(-j) + 서로 영향을 주는 시험은 RUN_SERIAL
2. scripts/check-parallel.ps1 — 네트워크 시험 묶음(라벨 net)을 슬롯 3개로 동시에 3회, 실패 0
3. 병렬 ctest(check.ps1) 3회 연속 실패 0
4. 흔들리는 시험 4개를 조건 대기 · 슬롯 포트로(약하게 하지 않음)
5. 증명이 통과하면 AGENTS.md serial_checks: false

## 진행
- [x] check.ps1: `NVR_CTEST_JOBS`(기본 max(2, CPU/2)) → `ctest -j`. check.sh 도 같이(파일 머리에 "둘을 함께 고친다")
- [x] 라벨 net: apps/nvr-server/tests/{integration,media,onvif,rtsp}/CMakeLists.txt(디렉터리 속성 `LABELS net`) ·
      apps/nvr-client/CMakeLists.txt(tests/e2e · tests/e2e_driver) · tools/onvif-sim/CMakeLists.txt(onvif_sim_tests). `ctest -N -L net -LE perf` → 176개
- [x] scripts/check-parallel.ps1 — 빌드 없이 build/check 를 쓴다(ctest · nvr-deps 경로는 CMakeCache.txt 에서). 슬롯 N 개를 이 프로세스가
      잡아 쥐고, 회차마다 슬롯마다 `ctest -L net -LE perf -j <NVR_CTEST_JOBS 또는 CPU/2/슬롯수>` 를 그 슬롯의 NVR_PORT_BASE 로 동시에 띄운다.
      시작 전 `ctest -N` 으로 PRE_TEST 시험 목록을 한 번 만든다(아래 발견 3). 로그 data/check-parallel/slot-NN/round-R.log
- [x] apps/nvr-server/CMakeLists.txt: `nvr_server_test(... SERIAL "<gtest 필터>")` → 같은 실행 파일을 gtest_discover_tests TEST_FILTER 로
      두 번 등록(필터 밖 · 필터 안 + RUN_SERIAL). 지정: media `PrefetchPlayFirstFrameWithin100ms` · `LiveRemovalRevokesOnlyThatStreamWithinOneSecond`,
      onvif `MulticastDiscoverEndsWithinTimeout` · `MulticastFalseSendsNothingToGroup`(DECISIONS 6)
- [x] 흔들리는 시험
  - `RtspClientUdp.StreamsOverUdp`: 시험 안의 mediamtx 직접 기동 → `TestCameraOptions::udp`(rtspTransports [udp, tcp]) 로 TestCamera 를 쓴다 —
    같은 슬롯 포트(RTP/RTCP 짝 포함) · 새 포트로 3번 다시 · 실패 때 로그(DECISIONS 4)
  - `MediaTlsTest.OneTicketConnectionOpensTwoCamerasWithPerOpenTickets`: 순서 문제는 앞 작업이 고쳤다. 남은 기본 5초 대기(HELLO_OK · STREAM_INFO ·
    재생 STREAM_INFO)를 판정에 쓰지 않는 15초 조건 대기로(단언 그대로)
  - `RegionGroupTest.NameFieldFollowsSelectionEvenWithFocus`: 크래시는 앞 작업이 고쳤다. 픽스처 `page()` 의 첫 불러오기 대기를 5초 → 15초 조건 대기(`test::waitUntil`)
  - `GridViewTest.EventBlinksThenStaysUntilCleared`: main 에 없음(client-batch 에만) — DECISIONS 3
- [x] 병렬 실행에서 새로 드러난 결함
  - 포트 할당기가 다른 프로그램의 0.0.0.0 TCP 리스너를 놓침 → `RtspClientClose.StopGivesNoCallbacksAndConnectFailureIsNetwork` 실패. C++ · Python
    할당기에 TCP 0.0.0.0 bind 확인 추가 + 회귀 시험 `PortAllocator.SkipsPortsWithWildcardListener` · `test_allocator_skips_wildcard_listener`(DECISIONS 5)
  - `test_portslot.test_aligned_port_base_prefers_that_slot`(onvif_sim_tests): 자식이 os.replace 로 만든 파일을 곧바로 읽다 PermissionError →
    읽힐 때까지 조건 대기. 같은 패턴인 tests/portslot/run_portslot_test.ps1 도 `Read-ChildOut` 로
- [x] AGENTS.md `serial_checks: false`

## 발견
1. 이 PC 에는 슬롯 범위(20000–39999) 안에서 듣는 상주 프로그램이 있다: 0.0.0.0:21300(I3GProc — 슬롯 3 블록 0 의 첫 포트) · 0.0.0.0:36039 · 36523(innorixas) ·
   [::]:24508(StreamDock) · 127.0.0.1:20500 · 23129 · 23519 · 31026 · 31027 · 34581 등(`Get-NetTCPConnection -State Listen`). Windows 는 0.0.0.0:P 리스너가
   있어도 127.0.0.1:P bind 를 허락한다 → 할당기가 와일드카드도 봐야 한다(고침).
2. `GridViewTest.EventBlinksThenStaysUntilCleared` 는 client-batch 브랜치(apps/nvr-client/tests/gridview/grid_view_test.cpp:735)에만 있다.
3. gtest_discover_tests(PRE_TEST)는 ctest 를 띄울 때 실행 파일이 목록 파일보다 새로우면 목록을 다시 쓴다. 같은 빌드 폴더에서 ctest 두 개가 그때
   동시에 뜨면 목록 파일에 시험이 두 번 들어간다(실제로 겪음: 1082개, 같은 이름 시험이 동시에 돎). check-parallel.ps1 은 시작 전 `ctest -N` 으로
   목록을 먼저 만든다. 다른 worktree 는 빌드 폴더가 따로라 상관없다. 직접 돌릴 때도 빌드 직후 같은 빌드 폴더에 ctest 를 둘 이상 띄우지 않는다.
4. check.ps1 이 잡는 슬롯 번호는 다른 worktree 가 쥔 것에 따라 바뀐다(이번에 3 · 4 · 6 · 7 등).

## 검증 기록(이 세션, Windows · 논리 CPU 32 → ctest -j 16, 다른 worktree 빌드가 함께 돌던 부하)
- 기준: 변경 전 check.ps1(직렬)은 빌드 뒤 ctest 시작에서 시간 절약으로 멈췄다. 앞 main accept 가 통과한 상태를 기준으로 본다.
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`(병렬, 라벨만 더한 판) → 1033/1033 통과, 292초, 종료 0
- `scripts/check-parallel.ps1`(1차) → 9 실행 중 1 실패: onvif_sim_tests(test_portslot PermissionError) → 고침
- `ctest -R "portslot|onvif_sim" -j 2` → 2/2 통과
- check.ps1(중간판) → 1033/1033 통과, 503초
- check.ps1 run A(1차) → 1 실패 `RtspClientClose.StopGivesNoCallbacksAndConnectFailureIsNetwork`(tcp->ok true, 슬롯 3 = 21300) + 발견 3 의 중복 등록 → 할당기 고침
- **최종 증명(모든 변경 포함)**
  - check.ps1 run A → `100% tests passed, 0 tests failed out of 1034`, 152초, 종료 0
  - `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check-parallel.ps1` → 슬롯 4 · 6 · 7, 회차 3, 9 실행 모두 `176/176`, 종료 0
  - check.ps1 run B → 1034/1034, 192초, 종료 0
  - `ctest -R "RtspClientUdp.StreamsOverUdp|MediaTlsTest.OneTicket…|RegionGroupTest.NameField…|RtspClientClose.StopGives…" -j 4 --repeat until-fail:15` → 4/4(각 15회) 통과
  - check.ps1 run C → 1034/1034, 114초, 종료 0
- RUN_SERIAL 등록 확인: `ctest -N --show-only=json-v1` 에서 RUN_SERIAL = 위 4개 + 기존 perf 3개
- `bash -n scripts/check.sh` → ok(Linux 에서 실제로 돌리지는 못했다)

## 남은 일
- 없음(이 카드 범위). client-batch 가 main 에 들어오면 GridViewTest 를 병렬 check 에서 다시 본다.
- 계약 1 문구("127.0.0.1 TCP · UDP bind 확인")는 구현이 더 엄격해졌다(TCP 0.0.0.0 도) — factory 계약 문서를 고칠 일이 있으면 같이.
