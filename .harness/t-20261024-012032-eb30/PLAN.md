# PLAN — c3 리소스 측정(이 PC: PDH · DXGI / 서버: health) (factory f-20261024-002920-8040)

## 목표
apps/nvr-client/src/sysmon/ 에 계약 6 을 구현한다.
- 계약 6 원문(계획 세션 기록 `C:\Users\lsiri\.claude\projects\D--workspace-cpp-nvr--harness-worktrees-f-20261024-002920-8040-plan\*.jsonl` 의 contracts):
  `sysmon::LocalResourceSampler : QObject` — `start(int interval_ms = 1000)` · `stop()` · `ResourceSnapshot snapshot() const` · signal `updated(ResourceSnapshot)`; scope ThisPc, 측정 불가 항목은 percent -1.
  `ResourceSnapshot sysmon::fromHealthJson(const nlohmann::json&)` — GET /api/v1/system/health 응답 → scope Server.
- 네임스페이스 `nvr::client::sysmon`(계약 2). 공용 타입은 src/common/resource_types.h(c1).

## 진행
- [x] `src/sysmon/resource_format.h/.cpp` — clampPercent(NaN·무한 → -1, <0 → 0, >100 → 100) · formatBytes(1024 단위 "GB") · formatRate(B/s·KB/s·MB/s) · formatMbps · formatPercent("측정 불가")
- [x] `src/sysmon/local_resource_sampler.h/.cpp`
  - QThread 하위 클래스 SamplerThread::run() 안에서 Probe(PDH 질의 · DXGI 어댑터)와 QTimer 를 만들고 exec(). 표본은 QMetaObject::invokeMethod(Queued)로 샘플러 스레드에 넘겨 last_ 갱신 + updated.
  - generation_ 으로 stop 뒤 늦게 도착한 표본을 버린다. stop = quit + wait + delete. 소멸자 = stop.
  - Probe 생성 때 기준 수집 1회 → 첫 updated 는 interval 뒤(PDH 비율은 두 번 읽어야 나옴). 주기 하한 100ms.
  - CPU: `\Processor Information(_Total)\% Processor Utility`(없으면 `% Processor Time`) · NOCAP100 후 clamp.
  - 디스크: `\PhysicalDisk(_Total)\% Idle Time` → 100 − idle, items 읽기/쓰기 B/s · 시스템 드라이브(GetSystemWindowsDirectoryW 앞 3글자) GetDiskFreeSpaceExW.
  - NET: `\Network Interface(*)\Bytes Total/sec` 합 × 8 ÷ `Current Bandwidth` 합, items 수신/송신 Mbps · 대역폭(합).
  - RAM: GlobalMemoryStatusEx, items 사용/전체/사용 가능 GB.
  - GPU: `\GPU Engine(*engtype_3D)\Utilization Percentage` 인스턴스를 `luid_…` 로 어댑터별 합 → 최댓값. 카운터가 없거나 못 읽으면 -1 '측정 불가'. DXGI(IDXGIFactory1 → EnumAdapters1, 소프트웨어 제외 → IDXGIAdapter3::QueryVideoMemoryInfo LOCAL)로 items 에 "어댑터 이름 = 3D n% · 이 앱 메모리 x / 예산 y".
  - 카운터는 PdhAddEnglishCounterW(한국어 Windows 에서 번역된 이름 때문).
- [x] `src/sysmon/server_health.h/.cpp` — fromHealthJson. 읽는 키는 헤더 주석과 DECISIONS 1. 다섯 항목을 늘 돌려주고 숫자가 아닌 값 · 빠진 키 · 객체가 아닌 입력은 -1.
- [x] `tests/sysmon/sysmon_test.cpp` — 10개: SysmonFormat.ClampPercent · Units / LocalResourceSampler.RealSamples(500ms × 3회 ≈ 2.7초, CPU · RAM 0~100, RAM items) · SamplesOffGuiThread · StartStopRepeated(5회 + 재시작 + 두 번 stop, stop 뒤 updated 없음) · DestructorJoinsThread(QPointer<QThread> 가 소멸 뒤 null) / FromHealthJson.CurrentServerShape · Full · MissingKeys · WrongTypes
- [x] 전체 scripts/check.ps1 — 결과는 아래 "검증"

## 알아 둘 것
- 빌드: CMake 는 VS 내장(`C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`). PATH 에 없음.
- 시험 실행: PATH 에 `D:\workspace_cpp\nvr-deps\ffmpeg\bin` 과 `nvr-deps\Qt\6.*\msvc2022_64\bin`, QT_QPA_PLATFORM=offscreen.
- 서버 health 는 현재 리소스 키가 없다 → 서버 범위 배지는 모두 '측정 불가'. 서버 쪽 변경 필요(DECISIONS 1).
- DXGI CurrentUsage 는 프로세스 단위(DECISIONS 2).

## 검증(이 세션에서 돌린 것)
- `cmake --build build/check --config Release --target nvr_client_sysmon_test nvr-client` → warning · error 줄 없음.
- `build/check/bin/Release/nvr_client_sysmon_test.exe` → 10/10 통과(약 4초). 이 PC 실측 출력 예:
  CPU 36.2% · GPU 9.3%(NVIDIA Quadro M2000=3D 9% · 메모리 0.0 / 3.3 GB) · RAM 70.9%(11.3 / 15.9 GB) · 디스크 0.2%(읽기 128 KB/s, C: 200.8 / 232.2 GB) · NET 0.0%(수신 0.1 · 송신 0.3 Mbps, 대역폭 1000 Mbps)
- `--gtest_repeat=5` → 5회 모두 10/10 통과.
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, 로그에 "warning" 0건, "100% tests passed, 0 tests failed out of 317"(c1 때 307 + 이 카드 10개). 이전에 불안정했던 MediaTicket 시험도 이번엔 통과.

## 남은 일
- 이 카드 범위 안에서는 없음. AppBar 연결(c2/c11)과 서버 health 리소스 키 추가(서버 카드)는 다른 카드.
