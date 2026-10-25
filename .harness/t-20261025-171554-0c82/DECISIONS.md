# 결정 기록 — c02 포트 슬롯 공용 헬퍼

## 1. 카메라 오프셋을 OFFSETS 표에 어떻게 넣나
- options: (a) OFFSETS["camera"] = 20(카메라 k 는 20 + k) · (b) camera_1..camera_79 를 모두 키로 · (c) 표에서 빼고 함수로만
- chosen: (a)
- why: 계약 2 의 표가 "camera k(1부터) = 20+k" 이고 Get-NvrPort 도 -Name camera -Camera k 로 받는다 — 같은 모양이 가장 단순하다(pattern: follow-recommended).
- effect: Python 은 `OFFSETS["camera"] + k`, PowerShell 은 `Get-NvrPort -Name camera -Camera k`. 바꾸려면 portslot.OFFSETS · NvrPortSlot.psm1 의 $Offsets 를 함께 고치면 tests/portslot 이 표 일치를 다시 본다.

## 2. 계약에 없는 보조 API 를 더하나
- options: (a) 계약 이름만 · (b) 시험과 정리에 필요한 최소 보조를 더함
- chosen: (b) — C++ `FileLock::path()`, Python `PortAllocator` 클래스(+`close()`)와 `acquire_block` 의 키워드 인자 `root` · `skip`, PowerShell 반환 객체의 `Handle` 속성과 보관 프로세스 본체 `Invoke-NvrPortSlotKeeper`(새 powershell 이 Import-Module 해 부르므로 내보내야 한다)
- why: 계약 이름 · 모양은 모두 계약대로 두고, 시험이 임시 잠금 폴더로 새 할당기를 만들고 풀 수 있어야 해서다(앞선 O22 작업의 결정 ③ 과 같은 방식 — pattern: reuse).
- effect: 계약 API 를 쓰는 다른 카드에는 영향이 없다. 보조 이름은 지워도 시험만 고치면 된다.

## 3. -Keeper 보관 프로세스를 어떻게 띄우고 준비를 알리나
- options: (a) Start-Process(숨은 창)로 powershell -Command "Import-Module …; Invoke-NvrPortSlotKeeper …" 를 띄우고 임시 '준비 파일'에 'ok <슬롯>' / 'error <메시지>' 를 받음 · (b) 표준 출력 파이프로 받음
- chosen: (a)
- why: 파이프를 물려주면 ctest · 부모 셸이 보관 프로세스가 끝날 때까지 출력 끝을 기다리게 된다. Start-Process(ShellExecute)는 핸들을 물려주지 않는다.
- effect: 준비 파일은 %TEMP% 에 만들고 읽은 뒤 지운다. 60초 안에 준비되지 않으면 throw.

## 4. 시험 할당기의 선호 슬롯
- options: (a) 시험의 할당기 대부분을 슬롯 49 선호로 · (b) 기본 순서(슬롯 0 블록 0 부터)
- chosen: (a) — 순서 자체를 보는 시험(정렬되지 않은 NVR_PORT_BASE)만 슬롯 0 에서 포트 하나를 받는다
- why: 시험은 임시 잠금 폴더를 쓰므로 실제 할당기와 블록 잠금으로 배타적이지 않다. bind 확인이 실제 시험 포트와 겹칠 가능성을 줄이려고 자동 순서상 가장 늦게 쓰이는 끝 슬롯을 쓴다.
- effect: 시험만의 선택이다. 헬퍼 동작은 계약 그대로.

## 5. tests/portslot 등록 범위
- options: (a) 계약대로 WIN32 에서만 · (b) pwsh 가 있는 Linux 도
- chosen: (a)
- why: 계약 문구가 "WIN32 에서 powershell" 이다. 모듈은 .NET 의 FileShare.None(Linux 에선 flock)을 쓰므로 Linux pwsh 에서도 같은 규칙이 되지만 공개 CI 에서 시험하지는 않는다.
- effect: Linux 에서 돌리려면 tests/portslot/CMakeLists.txt 의 `if(NOT WIN32) return()` 를 빼면 된다(시험 스크립트의 경로 비교 `data\demo` 는 Join-Path 로 만들어져 있어 그대로 쓸 수 있다).

## 6. 이 카드 범위 밖에서 바뀌어야 하는 것
- 없음. support/CMakeLists.txt 는 *.cpp(시험 제외)를 nvr_test_support 로, *_test.cpp 를 nvr_test_support_test 로 이미 모으고, tests/CMakeLists.txt 는 하위 폴더를, onvif_sim_tests 는 tests/test_*.py 를 이미 모으므로 등록 파일을 고치지 않았다.
- 참고(c03 · c09 의 몫): allocatePort 를 processAllocator() 로 바꾸는 일, check.ps1 이 Enter-NvrPortSlot 을 부르는 일은 이 카드가 하지 않았다.
