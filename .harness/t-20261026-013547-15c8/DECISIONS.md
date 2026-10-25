# DECISIONS — t-20261026-013547-15c8 (factory f-20261025-152126-deaa c09 · ctest 병렬)

## 1. check-parallel.ps1 의 "네트워크 시험 묶음" 을 어떻게 고를까
- options: (a) ctest 라벨 `net` 을 붙이고 `-L net` 으로 고른다 (b) `ctest -N --show-only=json-v1` 의 실행 파일 경로로 고른다 (c) 시험 exe 를 직접 띄운다
- chosen: (a) — 서버 integration · media · onvif · rtsp 폴더는 디렉터리 속성 `LABELS net`, 클라이언트 `e2e` · `e2e_driver` 는 gtest_discover_tests 의 `LABELS net`, onvif-sim 은 시험 속성 `LABELS net`
- why: pattern: follow-recommended · reuse — ctest 라벨은 이 저장소가 이미 쓰는 고르기 방식(perf · load · fuzz · supply_chain). 사람이 `ctest -L net` 으로도 돌릴 수 있다. (c) 는 DLL 경로 문제(failure-log 의 시스템 오류 창)를 되풀이한다
- effect: 묶음을 바꾸려면 해당 CMakeLists 의 `LABELS net` 을 더하거나 뺀다

## 2. "클라이언트 e2e" 에 scripts/e2e.ps1(헤디드 GUI 시나리오)을 넣을까
- options: (a) ctest 의 클라이언트 종단 시험(nvr_client_e2e_test · nvr_client_e2e_driver_test)만 (b) scripts/e2e.ps1 도 슬롯마다 돌린다
- chosen: (a)
- why: pattern: speed · follow-recommended — e2e.ps1 은 별도 프리셋(build/e2e) 빌드 · 실제 창 · 데모 서버를 띄우는 무거운 경로이고 check.ps1 에 넣지 않는다고 스스로 밝힌다. 이 카드의 증명은 check(ctest) 의 동시 실행 안전성이다
- effect: 필요하면 check-parallel.ps1 회차 안에 `scripts/e2e.ps1 -NoBuild` 를 슬롯마다 더한다(NVR_PORT_BASE 를 물려받는다)

## 3. main 에 없는 GridViewTest.EventBlinksThenStaysUntilCleared 를 어떻게 할까
- options: (a) 이 작업에서 client-batch 의 시험 · 화면 코드를 들여와 고친다 (b) main 에 없음을 기록하고 이 작업 범위에서 뺀다
- chosen: (b)
- why: pattern: follow-recommended — 이 시험은 client-batch 브랜치(apps/nvr-client/tests/gridview/grid_view_test.cpp:735)에만 있고, 들여오려면 그 브랜치의 타일 상태 T0–T13 작업 전체가 따라와야 한다(브랜치 합치기는 금지 · 범위 밖). 그 시험은 타일 시계(clk.advanceMs)로 재므로 슬롯 포트와 무관하다
- effect: client-batch 가 main 에 들어온 뒤 check-parallel.ps1 · 병렬 check.ps1 에서 다시 본다

## 4. 흔들리는 RtspClientUdp.StreamsOverUdp 를 어떻게 고칠까
- options: (a) 시험 안의 mediamtx 직접 기동 코드에 진단 · 대기만 더한다 (b) TestCamera 에 `udp` 옵션(rtspTransports [udp, tcp])을 더하고 시험은 TestCamera 를 쓴다
- chosen: (b)
- why: pattern: reuse — 같은 기동 · 재시도(새 포트로 3번) · 실패 때 mediamtx/ffmpeg 로그를 TestCamera 가 이미 갖고 있다. 예전 실패("UDP 를 연 mediamtx 를 띄우지 못했다")는 원인 로그가 남지 않았다
- effect: `TestCameraOptions::udp`(기본 false — 다른 시험은 그대로 TCP 전용). 되돌리려면 시험을 git 이력의 직접 기동판으로

## 5. 포트 할당기가 다른 프로그램의 0.0.0.0 리스너를 놓치는 문제
- options: (a) '죽은 포트' 시험만 고친다(포트를 bind 해 쥔 채로 쓴다) (b) 할당기(C++ port_slot.cpp · Python portslot.py)의 bind 확인에 TCP 0.0.0.0 bind 를 더한다
- chosen: (b)
- why: pattern: broad · verify — 실제 원인을 잡았다: 이 PC 의 I3GProc 가 0.0.0.0:21300(슬롯 3 블록 0 의 첫 포트)에서 듣는데 Windows 는 127.0.0.1:21300 bind 를 허락해 할당기가 빈 포트로 내줬고, `RtspClientClose.StopGivesNoCallbacksAndConnectFailureIsNetwork` 의 '죽은 포트' 연결이 성공했다. 같은 일이 어떤 시험이든 일어날 수 있어 할당기에서 막는다. UDP 는 127.0.0.1 만 본다(UDP 0.0.0.0 bind 는 방화벽 창 위험이 있고, 더 구체적인 127.0.0.1 소켓이 이긴다)
- effect: 슬롯 범위 안의 상주 프로그램 포트는 건너뛴다(블록 50개 중 몇 개 손실). 계약 1 의 "127.0.0.1 TCP · UDP bind 확인" 보다 엄격하다 — 계약 문구는 그대로 두고 주석에 적었다

## 6. "서로 영향을 주는 시험" 만 RUN_SERIAL 로 어떻게 묶을까
- options: (a) 해당 시험을 `*_perf_test.cpp` 처럼 따로 파일 · 실행 파일로 옮긴다 (b) `nvr_server_test(... SERIAL "<gtest 필터>")` — 같은 실행 파일을 gtest_discover_tests TEST_FILTER 로 두 번 등록(나머지 · SERIAL 묶음)
- chosen: (b)
- why: pattern: follow-recommended — 시험 코드를 옮기지 않고(픽스처가 파일 안 익명 이름공간에 있다) CMake 한 곳에서 목록을 본다. 지정: 시간 상한 `MediaServerTest.PrefetchPlayFirstFrameWithin100ms` · `MediaRevokeTest.LiveRemovalRevokesOnlyThatStreamWithinOneSecond`, PC 전역 멀티캐스트 3702 `OnvifDiscovery.MulticastDiscoverEndsWithinTimeout` · `OnvifDiscoveryTargets.MulticastFalseSendsNothingToGroup`
- effect: 시험을 더하거나 빼려면 apps/nvr-server/tests/{media,onvif}/CMakeLists.txt 의 SERIAL 필터를 고친다. RUN_SERIAL 은 한 ctest 안에서만 유효하다(다른 worktree 의 검사와는 겹칠 수 있다 — 그 시험들은 조건 대기로 견딘다)
