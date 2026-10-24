# PLAN — Linux 이식 마무리(ubuntu-24.04 CI 시험 실패 3건)

## 목표
GitHub Actions ubuntu-24.04(GCC 13)의 `scripts/check.sh` 에서 실패한 시험 3개를 Linux 에서도 통과하게 한다. Windows 동작은 바꾸지 않고, 시험 판정 조건은 그대로 둔다.
이 PC 에는 Linux 가 없다 → **Linux 미실행**. Linux 확인은 CI 로 한다.

## 진행
- [x] 1. `LocalResourceSampler.RealSamples` — Linux 측정 구현
  - `apps/nvr-client/src/sysmon/local_sampler_probe.h`(새): 플랫폼 공통 인터페이스 `ResourceProbe` · `makeResourceProbe()` · `unavailableMetric()`
  - `local_sampler_win.cpp`(새): 예전 `local_resource_sampler.cpp` 의 `#ifdef _WIN32` Probe 를 그대로 옮김(`ResourceProbe` 상속만 더함)
  - `local_sampler_linux.cpp`(새): CPU `/proc/stat` 차이(전체 + 코어별 `CPU n` 행) · RAM `/proc/meminfo`(MemTotal · MemAvailable, 행 `사용` · `전체` · `사용 가능` — Windows 와 같음) · 디스크 `/proc/diskstats` io_ticks(물리 디스크 평균 = Windows 100−%Idle 과 같은 뜻) + 읽기/쓰기 속도 + `statvfs(appDataDir())` · 네트워크 `/proc/net/dev` 차이(lo 제외) + `/sys/class/net/*/speed` 합으로 사용률 · GPU 측정 불가(시험은 GPU 를 `expectWellFormed` 로만 본다 — -1 + "측정 불가" 허용)
  - `local_resource_sampler.cpp`: 표본 스레드 · 공용 부분만 남김
  - `apps/nvr-client/CMakeLists.txt`: `*_linux.cpp`/`*_win.cpp` 를 플랫폼에 따라 `list(FILTER … EXCLUDE)`
- [x] 2. `Process.BadExecutableThrows` — `apps/nvr-server/tests/support/process.cpp` POSIX 생성자: CLOEXEC 파이프(Linux 는 `pipe2(O_CLOEXEC)`)로 자식의 로그 열기 · `execve` 실패 errno 를 부모에 보내고, 부모가 `read` 로 받아 자식을 거둔 뒤 `runtime_error`. exec 성공이면 파이프가 닫혀 `read` 가 0.
- [x] 3. `onvif_sim_tests` `test_reboot` — `tools/onvif-sim/onvif_sim.py` `Sim.reboot`: 송출 ffmpeg 를 직접 멈추고 mediamtx API(`ready_paths`)로 경로가 닫힌 것(최대 5초)을 본 뒤 HTTP 를 닫는다. 감독 루프와는 `publisher_lock` 으로 엇갈리지 않게 함. 중단 시간은 HTTP 를 닫는 때부터.
  - 코드로 본 원인: 예전에는 HTTP 만 바로 닫고 송출은 감독 루프(0.3초 주기)가 나중에 SIGTERM 으로 멈췄다. 시험은 HTTP 닫힘을 보자마자 ffprobe 를 띄우므로, ffprobe 가 빨리 뜨는 Linux 에서는 송출이 남은 틈에 DESCRIBE 가 성공한다. (Linux 에서 재현하지 못했다 — 추정)

## 결정
DECISIONS.md 1~5 참고(코어별 행 모양 · 네트워크 인터페이스 범위 · 디스크 공간 대상 · 재부팅 고치는 자리 · 로그 열기 실패 시 throw).

## 확인(이 세션에서 실행)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → **exit=0**, `100% tests passed, 0 tests failed out of 495`(Disabled 2개는 원래 비활성 도우미). `LocalResourceSampler.*` 4개 · `Process.*` 4개 · `onvif_sim_tests`(63초) 통과.
- Linux 샘플러 문법: MSVC `cl /std:c++20 /permissive- /W4 /Zs` 로 `local_sampler_linux.cpp` 를 컴파일(가짜 `<sys/statvfs.h>` 만 $TEMP 에 두고 Qt 헤더는 실제 것) → 경고 · 오류 없음.
- `process.cpp` POSIX 부분은 이 PC 에서 컴파일할 수 없어 man 페이지 기준으로 검토만 했다: `pipe2`(unistd.h, g++ 는 `_GNU_SOURCE` 를 늘 정의) · `O_CLOEXEC`(fcntl.h) · `read`/`write`/`close`/`_exit`(unistd.h) · `std::strerror`(cstring) · `errno`(cerrno).
- Python: `ast.parse` 로 onvif_sim.py 문법 확인.

## 남은 일
- CI(ubuntu-24.04)에서 세 시험이 통과하는지 확인. 실패하면 위 "코드로 본 원인" 이 틀렸을 수 있다 — onvif-sim 은 `run-<port>/processes.log` · `mediamtx.log` 를 본다.
