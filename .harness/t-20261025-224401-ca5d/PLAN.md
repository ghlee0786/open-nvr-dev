# PLAN — c2 O12 서비스 등록 · 하드닝 · IHostProbe (factory f-20261025-175149-08dd)

## 목표
작업 목록 O12(PRD R22.1 · R14): 계약 4 의 `IHostProbe`(Windows · Linux 구현 + 시험용 가짜)를 만들고, 계약 2 의
`app/service_host.cpp` 본문을 채운다 — `--install-service` · `--uninstall-service` · 시동 계정 확인(LocalSystem 거부) ·
와치독 · 정상 종료 표지(다음 시동의 비정상 종료 감사).

## 진행
- [x] `app/host_probe.h` — IHostProbe · 값 구조체 · `makeHostProbe()`
- [x] `app/host_probe_win.cpp` — 토큰(TokenUser · LocalSystem · Administrators 구성원) · GetNamedSecurityInfo(소유자 · 보호 여부 · 허용 항목) ·
      INetFwPolicy2(현재 프로필 켜짐 · 켜진 인바운드 규칙) · W32Time 서비스 상태 + 레지스트리 Type/NtpServer · 전원 구성(AC 절전 · 디스크 끄기) ·
      Windows Update 정책(NoAutoUpdate · AUOptions) · GetVolumePathName/GetVolumeInformation/GetDiskFreeSpaceEx
- [x] `app/host_probe_linux.cpp` — getuid/getpwuid · stat 모드 · `nft -j list ruleset`(읽기만) · `timedatectl` + /run/chrony · statvfs + /proc/mounts · unattended-upgrades 자동 재부팅
- [x] `app/watchdog.h/.cpp` — 박동이 상한 넘게 멈추면 콜백 한 번(조건 변수, sleep 없음)
- [x] `app/service_host.h/.cpp`(공용) — 순수 계획 함수 `expectedFirewallRuleNames` · `planFirewallRules` · `planFolderAcls` · `serviceAccountName`,
      `servicePreflight(cfg, probe)`, 수명 훅(표지 · 감사 · 이벤트 · 와치독), `setWatchdogForTest`
- [x] `app/service_host_win.cpp` — 서비스 생성/갱신(가상 계정 · 지연 자동 시작 · 복구 3회 60초 재시작 · 오류 종료에도 복구 · 서비스 SID) ·
      폴더 ACL(SetNamedSecurityInfo, 보호 DACL · 소유자) · 방화벽 규칙(같은 이름 지우고 새로) · 해제(멈춤 대기 → 삭제 · 규칙 삭제, 데이터는 남김) ·
      서비스 관리자 디스패처(별도 스레드) · 정지 요청 → SIGTERM · 종료 보고
- [x] `app/service_host_linux.cpp` — systemd 유닛 안내 + 2, 와치독 종료는 `_Exit`
- [x] `auth/audit_log.cpp` 분류 표에 `{"system.unclean_shutdown", "security"}` 한 줄
- [x] 시험: `tests/app/fake_host_probe.h` · `service_host_test.cpp`(9건) · `watchdog_test.cpp`(2건) · `host_probe_win_test.cpp`(2건) · `host_probe_linux_test.cpp`(1건, Linux 만)
- [x] Windows 빌드 · app 시험 30건 통과, GCC 14 구문 검사(Linux 파일 · 공용 파일 · 시험)
- [x] `scripts/check.ps1` 전체 — 결과는 아래 "검증"(흔들리는 RTSP UDP 시험 1건 외 통과)

## 새로 온 사람을 위한 위치
- 훅 호출 자리(c1, 고치지 않음): `app/server.cpp` 의 `runServer` — 맨 앞 `servicePreflight(cfg)`, 조립 뒤 `serviceStarted(routes)`, 대기 루프 `serviceTick()`, 끝 `serviceStopping()`.
  `app/main.cpp` 가 `--install-service` · `--uninstall-service` 를 설정 · kc_init 뒤, 시험 모드 거부 앞에서 `runServiceCommand` 로 넘긴다(개발 판은 main 이 인자를 거부).
- 계획 함수는 `service_host.h` 에 있다 — c3(--doctor)가 같은 기대값(규칙 이름 · ACL 표)을 여기서 가져다 IHostProbe 결과와 비교하면 된다.
- 규칙 이름: `"<productName> REST (TLS)"` · `"… Media (TLS)"` · `"… Peer (mTLS)"`(Edition 에서만). 포트는 Config(api_port · media_port · peer_port — 기본값은 Edition).
- 표지 파일: `<data>/server.running`(`kRunMarkerFile`, 내용 `{"started_us":…}`). 남아 있으면 감사 `system.unclean_shutdown`(result failed, reason run_marker_left, 보안 분류) + 이벤트(같은 type, severity 3).
- 와치독: `kWatchdogLimit` 120초. 멈추면 로그 `server.watchdog_stall` → 덤프 없이 종료(Windows TerminateProcess · Linux _Exit). 시험은 `setWatchdogForTest` 로 줄이고 콜백을 받는다.
- 설치 명령 출력: 항목마다 성공 `ok <항목>`(stdout) · 실패 `failed <항목>: <사유>`(stderr). 하나라도 실패면 1, 모르는 인자 2.

## 결정 · 발견
- DECISIONS.md 1~8. 요점: 계약 4 원문이 없어 R22.2 표로 IHostProbe 를 정함 · 클라이언트 대역은 `--client-cidrs`(없으면 LocalSubnet) ·
  서비스 디스패처를 servicePreflight 에서 별도 스레드로 · Linux 는 root 를 거부하지 않음 · R22.1 표대로면 관리자 콘솔이 `<data>/keys` 를 읽지 못함(알림).
- `BSTR` 은 `wchar_t*` 와 같은 형이다 — `utf8(BSTR)` 오버로드가 보통 `LPWSTR` 까지 받아 SysStringLen 으로 접근 위반이 났다. `bstrUtf8` 로 이름을 나눴다.
- 개발 판도 productName 이 같아 규칙 이름이 판마다 다르지 않다 — 개발 판은 `--install-service` 자체를 main 이 거부하므로 겹치지 않는다.

## 검증
- 빌드: `cmake --fresh -S . -B build/check -G "Visual Studio 18 2026" -A x64 -DNVR_DEPS=C:\workspace_cpp\nvr-deps` 후
  `cmake --build build/check --config Release --target nvr_server_app_test nvr-server` → 오류 0(경고는 기존 route_context.h C4996 뿐).
  (처음에 생성기 "Visual Studio 17 2022" 로 잘못 구성해 `--fresh` 로 다시 구성했다 — 이 PC 에는 VS 2026 만 있다.)
- `build/check/bin/Release/nvr_server_app_test.exe` → `[  PASSED  ] 30 tests.`(새 시험 13건 + 기존 17건)
- GCC 14(docker `gcc:14`, 컨테이너 이름 `$COMPOSE_PROJECT_NAME-gcc`, `--rm`): host_probe_linux.cpp · service_host_linux.cpp · service_host.cpp · watchdog.cpp ·
  service_host_test.cpp · host_probe_linux_test.cpp · watchdog_test.cpp 를 `-std=c++20 -fsyntax-only -Wall -Wextra` → 오류 · 새 경고 0
  (Linux 전체 빌드는 vcpkg 의존이 없어 돌리지 못했다).
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 8: 1023건 중 1022건 통과, 실패 1건 `RtspClientUdp.StreamsOverUdp`
  (`rtsp_client_test.cpp:367` `publisher` — 시험 카메라 송출 준비). 이 시험만 `ctest -R RtspClientUdp` 로 3번 다시 돌리니 통과 · 실패 · 통과 —
  부하에 따라 흔들리는 기존 시험이고 rtsp 영역(소유 밖)이며 이 카드의 코드와 닿지 않는다. 새 시험 13건은 모두 통과.
- 검사 도중 `service_host_win.cpp`(체크포인트 0 처리)를 고쳐 다시 빌드하고 `nvr_server_app_test.exe` → `[  PASSED  ] 30 tests.`

## 남은 일
- 실제 서비스 등록 · 방화벽 변경은 시험하지 않았다(목표가 금지). 관리자 PC 에서 설치판 빌드로 `--install-service` → `sc qc nvr-server` · `sc qfailure nvr-server` ·
  `icacls <data>` · `Get-NetFirewallRule -DisplayGroup "Open NVR"` 로 손으로 확인할 것.
- DECISIONS 8번의 바깥 변경(설치 관리자 인자 · 와치독 설정 키 · keys ACL 과 관리자 명령의 충돌).
