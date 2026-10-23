# 결정 기록 — t-20261024-063714-9850 (c4 · c5 · c10 들여오기 + 부하에 약한 클라이언트 시험)

## 1. 카드 브랜치의 "기준" 을 무엇으로 보나
- options: ① `git merge-base HEAD <브랜치>` ② 그 브랜치 마지막 커밋의 부모(작업이 갈라져 나온 통합 브랜치 지점)
- chosen: ② — c4 `119ac9b..13b3ab2`, c5 `1582556..82759a8`, c10 `2e3b37d..61c3b7f`
- why: 세 브랜치의 마지막 커밋은 이미 이 브랜치의 역사 안에 있다(합쳐졌다가 Revert 됨). 그래서 ① 은 브랜치 끝 자신이 되어 차이가 비어 버린다. 각 작업 브랜치는 통합 브랜치에서 커밋 하나(harness turn 1)만 더했으므로 그 부모가 기준이다. 세 차이 모두 새 파일만 더한다.
- effect: 가져온 파일 목록은 PLAN.md "진행 2". 다시 가져오려면 같은 `git diff <부모> <끝> -- . ':!.harness'` 를 적용하면 된다.

## 2. 넉넉한 상한을 얼마로 두나(클라이언트 시험)
- options: ① 모든 대기에 같은 큰 값(30초 등) ② 고치는 자리만, 원래 상한의 몇 배인 10초 ③ `test::waitFor` 의 기본값을 올린다
- chosen: ② — 디바운스 · 1초 재시도처럼 원래 1초 안팎에 끝나는 대기는 10초. sysmon 은 결정 3.
- why: 상한은 실패할 때만 다 쓰므로 늘려도 통과 시간은 그대로다. 공용 기본값(③)을 바꾸면 고치지 않아도 되는 수십 곳의 실패 진단 시간이 함께 늘어난다.
- effect: 각 호출의 숫자 하나. 판정 조건(횟수 · 크기 · 경과 시간 하한)은 그대로다.

## 3. `LocalResourceSampler.RealSamples` 를 어떻게 부하에 강하게 하나
- options: ① 상한만 늘린다(8초 → 수 분) ② 시험에서 표본 스레드를 보통 우선순위로 올리고 상한을 30초로 ③ 제품의 `thread_->start(QThread::LowPriority)` 를 바꾼다
- chosen: ② — `sysmon_test.cpp` 의 `startNormalPriority()` 를 표본을 기다리는 `RealSamples` · `StartStopRepeated` 에서 쓴다. 상한 `kSampleWaitMs = 30000`.
- why: 보통 우선순위 부하 프로세스 10개(이 PC 는 4코어 8스레드)로 재현하니 수정 전 시험은 "updated 0회" 로 실패하고 234초가 걸렸다 — 상한(8초)이 지난 뒤에도 소멸자가 LowPriority 스레드의 PDH 준비를 227초 기다렸다. 스레드가 아예 돌지 못하는 것이라 ① 로는 ctest 시간 제한(300초) 안에 들지 않는다. ③ 은 "영상에 CPU 를 양보" 하는 제품 판단을 바꾸므로 이 목표(시험만 고침) 밖이다. 시험이 보는 것은 표본의 내용 · 횟수 · 스레드 정리이지 우선순위가 아니므로 ② 는 판정을 약하게 하지 않는다.
- effect: 수정 뒤 같은 부하 10개에서 `LocalResourceSampler.*` 4개 모두 통과(RealSamples 4.7초). 제품 우선순위를 시험하려면 따로 시험을 두면 된다. 되돌리려면 `startNormalPriority` 를 `sampler.start` 로 바꾼다.

## 4. 부하 확인에서 `-R "nvr_client"` 가 클라이언트 시험을 하나도 잡지 않는 것
- options: ① 주어진 명령만 돌리고 그대로 보고 ② 주어진 명령은 그대로 돌리고, 클라이언트 시험 실행 파일 10개를 같은 부하에서 따로 3번 더 돌린다 ③ ctest 시험 이름에 접두사를 붙이도록 CMake 를 바꾼다
- chosen: ②
- why: ctest 시험 이름은 gtest 이름(`GridViewTest.…`)이라 `nvr_client` 와 맞지 않는다(`ctest -N -R nvr_client` → 0개). 목표가 보려던 것(클라이언트 시험이 부하에서 버티는지)을 확인하려면 따로 돌려야 한다. ③ 은 계약 1 의 "이 파일은 고치지 않는다" 에 걸리고 범위 밖이다.
- effect: 결과는 PLAN.md "검증". 앞으로 ctest 로 고르려면 `gtest_discover_tests(... TEST_PREFIX nvr_client.)` 같은 접두사를 더하면 된다(계약 1 을 바꾸는 일).
