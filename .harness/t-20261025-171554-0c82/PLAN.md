# PLAN — c02 포트 슬롯 공용 헬퍼(PowerShell · C++ · Python) + 단위 시험

factory f-20261025-152126-deaa 의 카드 c02. 계약 원문(전체)은 `.git/harness/factory/f-20261025-152126-deaa/run.json` 의 `plan.contracts`(1 · 2 · 3 절).

## 목표
계약 1 · 2 · 3 을 그대로 구현한다. 세 구현이 같은 잠금 파일 · 같은 공유 모드로 서로 배타적이어야 하고, 각 언어의 시험은
NVR_DEV_LOCK_DIR 를 임시 폴더로 둔다. 완료 신호: `scripts/check.ps1` 종료 코드 0.

## 진행
- [x] `scripts/lib/NvrPortSlot.psm1` — Get-NvrLockDir · Enter-NvrPortSlot(-Slot · -Keeper · -WatchPidFile) · Exit-NvrPortSlot ·
      Get-NvrPort · Get-NvrRunDir · Enter/Exit-NvrDesktopLock (+ 보관 프로세스 본체 Invoke-NvrPortSlotKeeper)
- [x] `apps/nvr-server/tests/support/port_slot.{h,cpp}` — nvr::test::slots(상수 · slotBase · blockBase · lockDir · FileLock ·
      envPortBase · PortAllocator · processAllocator · acquireSlot). Windows CreateFileW(공유 0), POSIX open + flock.
- [x] `tools/onvif-sim/portslot.py` — 표준 라이브러리만(Windows `_winapi.CreateFile` 공유 0, Linux `fcntl.flock`)
- [x] `apps/nvr-server/tests/support/port_slot_test.cpp` — 11건(자식 = 자기 exe 의 `PortSlotHelper.DISABLED_HoldSlotAndPort`)
- [x] `tools/onvif-sim/tests/test_portslot.py` — 10건(자식 = `python -c`)
- [x] `tests/portslot/` — CMakeLists.txt(WIN32 · powershell, Python3 있으면 -Python) · run_portslot_test.ps1 · portslot_child.ps1 · portslot_probe.py
- [x] Linux 빌드 · 실행 확인(docker ubuntu:24.04)
- [x] 전체 `scripts/check.ps1` 종료 코드 0 — 아래 '검증' 에 결과

## 새로 온 사람을 위한 위치
- 등록은 고치지 않았다: `apps/nvr-server/tests/support/CMakeLists.txt` 가 `*.cpp`(시험 제외)를 nvr_test_support 로,
  `nvr_server_test(nvr_test_support_test)` 가 `*_test.cpp` 를 모은다. `tests/CMakeLists.txt` 는 CMakeLists.txt 가 있는 하위 폴더를 모두 넣는다.
  `tools/onvif-sim/CMakeLists.txt` 의 onvif_sim_tests 는 `unittest discover -s tests` 라 test_portslot.py 를 함께 돈다.
- 자식 프로세스 시험 관례는 `test_support_test.cpp` 의 `ProcessHelper.DISABLED_*` 를 따랐다.
- PowerShell 파일은 저장소 관례대로 UTF-8 BOM(Windows PowerShell 5.1 이 한국어를 바르게 읽는다).
- 이 카드는 기존 allocatePort · 다른 시험 지원 · check.ps1 을 고치지 않는다(c03 · c09 의 몫).

## 발견
- 이 PC 는 Visual Studio 18 2026 만 있다(check.ps1 의 Find-Generator 가 고른다). 처음 손으로 구성할 때 VS 2022 로 잘못 줘서
  `build/check` 를 `cmake --fresh … -G "Visual Studio 18 2026"` 으로 다시 구성했다(build/ 는 git 밖).
- Windows PowerShell 5.1 의 `Start-Process -ArgumentList <배열>` 은 따옴표 없이 이어 붙인다 → 보관 프로세스 인자는 한 줄로 만든다.
- PortAllocator 가 쥔 블록 잠금은 Windows 에서 임시 폴더 삭제를 막는다 → Python PortAllocator 에 close() 를 두고 시험이 정리 전에 부른다.

## 검증(이 세션에서 돌린 명령과 결과)
- `build\check\bin\Release\nvr_test_support_test.exe --gtest_filter=PortSlot*:PortAllocator*` → 11 tests PASSED
- `python -m unittest discover -s tests -p test_portslot.py -v`(tools/onvif-sim 에서) → Ran 10 tests OK
- `powershell -NoProfile -ExecutionPolicy Bypass -File tests/portslot/run_portslot_test.ps1 -Root <worktree> -Python <python.exe>` → 37개 확인 모두 통과(보관 프로세스 30초 유예 포함 약 50초)
- docker `ubuntu:24.04`(g++ · libasio-dev · libgtest-dev): port_slot.cpp + process.cpp + port_slot_test.cpp + 작은 stub 빌드 → 11 tests PASSED, Python 10 tests OK
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, "100% tests passed, 0 tests failed out of 990"(비활성 1건 = 자식용 PortSlotHelper.DISABLED_HoldSlotAndPort).
  새 시험: PortSlot.* 8건 · PortAllocator.* 3건 Passed, onvif_sim_tests(test_portslot.py 포함) Passed 58.6초, portslot.powershell Passed 36.1초

## 남은 일
- 다른 카드: c03(allocatePort → processAllocator), c04 · c05 · c09(스크립트 · sim 이 Enter-NvrPortSlot · portslot 사용).
- C++ ↔ PowerShell 직접 교차 시험은 없다(같은 CreateFileW 공유 0 규칙. PowerShell ↔ Python 교차는 tests/portslot 이 본다).
