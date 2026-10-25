# 결정 기록 — c03 (C++ 서버 시험 지원 · 서버 시험의 포트 · 경로 격리)

## 1. mediamtx RTP/RTCP 짝을 take(2) 로 받을까, 짝수 시작을 보장할까
- options: (a) `take(2)` 그대로 — 블록 안 다음 포트가 홀수면 RTP 가 홀수가 된다 · (b) `take(3)` 을 받아 그 안의 짝수 시작 짝을 쓴다(하나 버림) · (c) 짝수가 나올 때까지 `take(2)` 반복
- chosen: (b) — `nvr::test::allocateRtpPortPair()` 를 test_support 에 두고 TestCamera · `RtspClientUdp.StreamsOverUdp` 가 함께 쓴다
- why: mediamtx 는 rtpAddress 가 짝수 · rtcpAddress 가 그다음이어야 한다. (a) 는 홀수 시작이면 mediamtx 가 설정을 거부해 흔들리고, (c) 는 버리는 포트 수가 정해지지 않는다. 같은 일을 하는 곳이 둘이라 헬퍼로 묶었다(pattern: follow-recommended · reuse)
- effect: 짝마다 포트 하나를 더 쓴다(블록 50개 중). 바꾸려면 `test_support.cpp` 의 `allocateRtpPortPair` 만 고치면 된다

## 2. "서로 다른 exe 두 개" 를 무엇으로 만들까
- options: (a) 다른 시험 exe(예 port_slot 시험) — 같은 폴더의 `*_test.cpp` 가 한 exe(`nvr_test_support_test`)로 묶여 있어 다른 exe 가 없다 · (b) CMake 로 도우미 exe 를 새로 만든다 — `support/CMakeLists.txt` 는 이 카드가 고칠 수 있는 경로 밖 · (c) 시험 exe 를 다른 이름으로 TempDir 에 복사해 함께 띄운다
- chosen: (c) — 원본과 복사본(`nvr_alloc_peer.exe`)을 동시에 띄우고, Windows 는 복사본이 빌드 폴더의 DLL 을 찾도록 PATH 앞에 원본 폴더를 넣는다
- why: 서로 다른 실행 파일 이미지 · 프로세스마다 따로인 `processAllocator()` 가 블록 잠금만으로 나뉘는지를 보는 시험이라 내용이 같은 복사본이어도 목적에 맞는다. 고칠 수 있는 경로 안에서 끝난다(pattern: autonomy)
- effect: 진짜 다른 도우미 exe 가 필요해지면 `support/CMakeLists.txt` 에 작은 exe 를 더하고 `ChildProcessesOfDifferentExesGetDisjointPortsInSlot` 의 `other` 만 바꾸면 된다

## 3. edition 시험의 `--port-base`(판 오프셋 80 · 81 · 443 · 444)를 어떻게 격리할까
- options: (a) 예전처럼 allocatePort 로 REST 자리만 맞추고 나머지는 운 — 나머지 포트가 다른 슬롯 블록에 떨어져 동시 실행과 부딪친다 · (b) 그 시험만 `--port-base` 대신 설정 파일 포트로 — 시험 목적(`--port-base` 가 포트를 정한다)을 잃는다 · (c) 네 포트가 걸친 슬롯 블록 둘의 잠금(`slot-NN-block-B.lock`)을 시험이 직접 쥐고 그 base 로만 띄운다
- chosen: (c) — `tests/edition/edition_server_test.cpp` 의 `leasePortBase`
- why: 시험을 약하게 하지 않고 계약 1 의 블록 잠금 규칙 안에서 격리된다(pattern: follow-recommended)
- effect: 잠금 파일 이름(`slot-%02d-block-%d.lock`)을 시험이 직접 만든다 — `support/port_slot.cpp` 의 `blockLockPath` 가 익명 이름 공간이라서다. **고칠 곳(이 카드 밖)**: `apps/nvr-server/tests/support/port_slot.h` 에 `std::optional<FileLock> tryLockBlock(int slot, int block)`(또는 `blockLockPath` 공개)을 두면 edition 시험의 이름 조립을 지울 수 있다

## 4. ServerProcess 의 데이터 폴더를 설정 파일 `data_dir` 로만 줄까, `--data-dir` 도 줄까
- options: (a) 설정 파일의 상대 `data_dir` 만(지금까지) · (b) `--data-dir <dir>/data` 만 · (c) 둘 다 — 같은 폴더를 가리킨다
- chosen: (c) — 개발 판 빌드에서만 `--data-dir` 를 붙인다(설치판 nvr-server 는 `--data-dir` 를 받지 않고 종료 코드 2)
- why: 목표가 "늘 --data-dir <TempDir>" 를 요구하고, 기존 주석의 목적(설정 파일 기준 상대 경로 해석 — `log.dir` 은 여전히 상대 경로라 계속 확인된다)도 지킨다
- effect: 설치판 구성에서 통합 시험을 돌리면 예전처럼 설정 파일의 `data_dir` 로만 간다. `server_env.cpp` 의 `ServerProcess::baseArgs` 한 곳에서 바꾼다
