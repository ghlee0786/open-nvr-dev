# 결정 기록 — t-20261026-051941-fcfd

## 1. ValidateSetup 시험을 check-parallel 의 묶음(라벨 net)에 어떻게 넣을까
- options: (a) `nvr_server_test` 에 `NET <gtest 필터>` 를 더해 그 시험만 라벨 net(SERIAL 과 같은 방식 — 필터로 두 번 discover) (b) app 폴더 전체에 `LABELS net` (c) check-parallel.ps1 에 `-Regex` 같은 선택 인자를 더해 라벨 밖 시험도 고르게
- chosen: (a) `NET "ValidateSetup*"`(ValidateSetup.* · ValidateSetupExe.*)
- why: app 폴더의 다른 시험(키 · 감시견 · 서비스 호스트 · 진단 꾸러미)은 포트를 쓰지 않는다 — 폴더째 넣으면 증명 묶음이 네트워크와 무관한 시험으로 불어난다. (c) 는 "net 묶음 = 포트를 쓰는 시험" 이라는 앞 작업(t-20261026-013547-15c8)의 결정을 흐린다. 이미 있는 SERIAL 의 필터 분리 방식을 그대로 다시 썼다(pattern: reuse · follow-recommended).
- effect: `apps/nvr-server/CMakeLists.txt` 의 `nvr_server_test_executable` · `nvr_server_test` 가 `NET` 을 받는다. SERIAL 과 함께 주면 구성 오류. 바꾸려면 `apps/nvr-server/tests/app/CMakeLists.txt` 의 `NET` 인자를 지우거나 필터를 고친다.

## 2. support 폴더(포트 슬롯 · 할당기 · 시험 카메라 시험)도 net 묶음에 넣을까
- options: (a) 넣는다(폴더 `LABELS net`) (b) 넣지 않는다
- chosen: (a)
- why: 이 폴더의 시험은 모두 실제 포트를 bind 하거나 mediamtx · ffmpeg 를 띄운다. 특히 임시 잠금 폴더로 실제 포트를 bind 하던 시험(이번에 고친 쪽)과 피해 시험(ValidateSetup · RtspClientClose)이 같은 묶음에서 슬롯 3개로 함께 돌아야 고친 것이 증명된다(pattern: broad · verify).
- effect: `scripts/check-parallel.ps1` 의 묶음이 support 시험만큼 길어진다. 빼려면 `apps/nvr-server/tests/support/CMakeLists.txt` 의 `set_property(DIRECTORY PROPERTY LABELS net)` 를 지운다.

## 3. 임시 잠금 폴더로 실제 포트를 bind 하는 시험을 어떻게 격리할까
- options: (a) 시험 동안 실제 잠금 폴더에서 그 블록(슬롯 0 의 블록 0 · 1, 슬롯 49 의 블록 전부)을 모두 쥔다 — 모두 잡히지 않으면 놓고 다시 기다린다(조건 대기, 240초) (b) RUN_SERIAL (c) 그대로 둔다
- chosen: (a). `test_support_test` 의 ChildProcesses 시험은 블록 여섯이 모두 빈 슬롯을 통째로 쥐고 그 슬롯을 자식에게 물려준다
- why: 충돌 상대는 다른 worktree 의 검사(별도 ctest)라 RUN_SERIAL(같은 ctest 안에서만 혼자 돈다)로는 막지 못한다. 블록 잠금은 이미 C++ · 파이썬 · PowerShell 이 공유하는 규칙이라 그대로 쓰면 된다(pattern: reuse). 일부만 쥔 채 기다리면 서로 기다리다 멈출 수 있어 전부 아니면 하나도 쥐지 않는다.
- effect: 새 함수 `slots::tryReserveBlocks` · `slots::reserveBlocks`(port_slot.h). 그 블록을 오래 쥔 다른 시험이 있으면 이 시험들이 그만큼 기다린다(최대 240초 뒤 실패 메시지). 블록 목록은 `port_slot_test.cpp` 의 `holdRealTestBlocks` · `test_portslot.py` 의 `hold_real_test_blocks` 에 있다.

## 4. RtspClientClose 의 '죽은 포트' 연결을 어떻게 굳힐까
- options: (a) 받은 포트를 0.0.0.0 에 bind 만 해(listen 없음) 쥐고 연결 제한(connect_timeout_ms)을 30초로, 대기를 60초로 (b) 연결 제한만 늘린다 (c) RUN_SERIAL
- chosen: (a)
- why: 실제 원인은 0.0.0.0 에서 듣는 상주 프로그램(I3GProc, 21300)에 연결이 닿은 것 — bind 해 쥐면 그 포트에서 아무도 들을 수 없어 거부가 확실하다(bind 만 하면 방화벽 확인 창도 뜨지 않는다). 거부 통지는 Windows 에서 약 2초(이번 실행 2.5초)라 부하에서 5초 기본 제한을 넘으면 "timeout" 으로 분류된다 — 판정(분류가 network)은 그대로다. srv-camera3 factory 카드도 같은 시험에 30000 을 골랐다 — 합칠 때 값이 어긋나지 않게 맞췄다(pattern: follow-recommended).
- effect: 시험 시간은 거의 그대로(거부까지 약 2초). 되돌리려면 `rtsp_client_test.cpp` 의 `hold` · `connect_timeout_ms` 줄을 지운다.

## 5. .dev/failure-log.md 의 "원인" 칸을 이 작업에서 고칠까
- options: (a) 고친다 (b) 고치지 않고 보고에 원인을 남긴다
- chosen: (b)
- why: main 의 최신 커밋(4b6e7a6)이 바로 그 줄 다음에 줄을 더했다 — 이 브랜치(b049e31 기준)에서 같은 곳을 고치면 하네스가 main 을 들일 때 충돌한다. 원인은 PLAN.md 와 최종 보고에 적었다.
- effect: 사람이 main 에서 failure-log 의 해당 줄(2026-10-26 04:24 · 04:54 · 05:13) "원인" 칸을 고치면 된다.

## 6. AllValidIsZero 의 볼륨 여유 공간(1 GB) 판정은 손댈까
- options: (a) 그대로 (b) 할당을 %로 바꿔 기계 상태를 읽지 않게
- chosen: (a)
- why: 이번 실패의 원인이 아니고(디스크 여유 123 GB, 낮은 디스크 경고 이벤트 없음), 바꾸면 "모두 정상" 경우의 여유 공간 판정이 빠져 시험이 약해진다.
- effect: 없음.
