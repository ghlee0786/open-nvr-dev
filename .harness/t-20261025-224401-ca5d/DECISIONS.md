# DECISIONS — c2 O12 서비스 등록 · 하드닝 · IHostProbe

## 1. 계약 4 의 IHostProbe 서명을 어디서 정할까 (목표 글에서 계약 4 원문이 잘려 보이지 않음)
- options: ① 원문을 찾을 때까지 멈춤 ② PRD R22.1 · R22.2 의 점검 표(계정 · ACL · 방화벽 · 시간 · 전원 · 업데이트 정책 · 볼륨)를 그대로 메서드로 만든다
- chosen: ② — `IHostProbe{account, folderAcl, firewall, timeSync, power, updatePolicy, volume}` + 값 구조체(HostAccount · FolderAcl · AclEntry · FirewallState · FirewallRule · TimeSyncState · PowerState · UpdatePolicyState · VolumeState), `makeHostProbe()`
- why: 저장소 · factory 작업 폴더 · ~/.harness 어디에도 계약 4 원문이 없었다. 목표가 열거한 OS API 와 R22.2 표가 같은 7가지를 가리킨다(pattern: autonomy · follow-recommended).
- effect: c3(--doctor)가 이 헤더를 그대로 쓴다. 계약 원문과 이름이 다르면 `app/host_probe.h` 한 파일과 `tests/app/fake_host_probe.h` 만 고치면 된다(구현은 메서드별로 나뉘어 있다).

## 2. 7443 · 7081 규칙의 "클라이언트 대역" 을 어디서 받을까 (Config 에 필드가 없고 설치 관리자는 인자 없이 부른다)
- options: ① config.h 에 필드 추가(소유 밖) ② `--install-service --client-cidrs <a,b>` 인자, 없으면 Windows 방화벽 키워드 `LocalSubnet` ③ 없으면 모든 주소
- chosen: ② (+ `--no-firewall` 로 설치 마법사의 Firewall=0)
- why: PRD R22.13 표가 "방화벽은 `--install-service`" 로 적었고 ClientCidrs 는 설치 마법사 값이다. 소유 밖 파일을 고치지 않고, 대역이 없을 때도 "모든 주소" 로 열지 않는다(pattern: follow-recommended).
- effect: 설치 관리자(O20/O25)가 `--install-service --client-cidrs "<ClientCidrs>"` 로 넘겨야 대역이 들어간다 — 지금 .iss 는 인자 없이 부르므로 로컬 서브넷으로 만들어진다. 바꾸려면 installer 의 RunStep 인자 한 줄.

## 3. 피어 · 증인 주소가 IP 가 아닐 때 (cluster.peers · witness 는 URL)
- options: ① 이름을 풀어(getaddrinfo) IP 로 ② IP 리터럴만 받고 이름은 항목별 실패 사유로
- chosen: ②
- why: 계획 함수를 순수 함수로 두라는 목표, 그리고 R22.1 이 "피어 · 증인 IP 만" 이라 했다. 이름을 풀면 설치 때의 DNS 결과로 규칙이 굳는다.
- effect: 이름 주소가 있으면 `--install-service` 가 1 과 사유를 낸다. 풀어 넣으려면 `planFirewallRules` 앞에서 이름을 IP 로 바꾸면 된다.

## 4. 서비스로 시작된 프로세스가 서비스 관리자와 주고받기 (main.cpp 는 c1 소유, StartServiceCtrlDispatcher 를 부르지 않음)
- options: ① main.cpp 를 고쳐 디스패처를 앞에 둔다(소유 밖) ② servicePreflight 에서 별도 스레드로 StartServiceCtrlDispatcherW 를 띄우고, 정지 요청은 std::raise(SIGTERM) 으로 main 의 대기 루프를 끝낸다
- chosen: ② — 콘솔 실행이면 디스패처가 곧바로 실패해 아무 일도 없다. 개발 판은 붙지 않는다.
- why: 디스패처가 없으면 서비스 관리자가 30초 뒤 "응답 없음"(1053)으로 죽여 설치 관리자의 "서비스 시작 → 상태 확인" 이 늘 실패한다. 소유 경로 안에서 해결된다(pattern: broad).
- effect: 정상 종료는 atexit 에서 SERVICE_STOPPED(정지 요청이 아니었으면 오류 코드 → FailureActionsOnNonCrashFailures 로 재시작), 와치독 종료는 TerminateProcess(서비스 관리자가 충돌로 보고 60초 뒤 재시작). main.cpp 에 디스패처를 두게 되면 `service_platform::attach` 만 바꾸면 된다.

## 5. Linux 의 "LocalSystem" 거부
- options: ① root(uid 0)도 거부 ② Windows LocalSystem 만 거부, Linux 는 admin=true 로 알리기만
- chosen: ②
- why: 목표 · PRD 가 정한 거부는 LocalSystem 이고, Linux 서버는 평가 구성 밖이다(R22.1). 컨테이너 CI 는 흔히 root 로 돌아 ① 은 Linux 시험을 깬다.
- effect: `HostAccount.local_system` 은 Linux 에서 늘 false. root 거부가 필요하면 servicePreflight 에서 `acc.admin` 도 보면 된다.

## 6. 와치독 상한 · 설정 방법 (config.h 는 소유 밖)
- options: ① 설정 파일 키 ② 상수 `kWatchdogLimit`(120초) + 시험용 `setWatchdogForTest(limit, on_stall)` ③ 환경 변수
- chosen: ② — Watchdog 클래스 자체는 상한 · 콜백을 생성자로 받는다
- why: 주 루프는 200 ms 마다 돌지만 역할 전환 때 ONVIF 확인 · 저장 정리 한 번이 수십 초 걸릴 수 있다. 소유 밖 Config 를 건드리지 않는다.
- effect: 운영에서 바꾸려면 config.h 에 키를 두고 serviceStarted 에서 `setWatchdogForTest` 대신 그 값을 쓰면 된다.

## 7. 폴더 ACL 의 권한 수준 (R22.1 표는 "쓰기 · 읽기/실행" 수준만 말함)
- options: 서비스 계정에 full / modify
- chosen: 프로그램 = Administrators full + 서비스 read_execute, `<data>` = Administrators full + 서비스 modify, `<data>/keys` = 서비스 modify + SYSTEM full(Administrators 는 소유자로만, 항목 없음), 로그 = 서비스 modify + Administrators read. 모두 상속 끊음.
- why: 표 그대로이고, 서비스 계정이 ACL 을 다시 쓸 권한(WRITE_DAC)은 주지 않는다.
- effect: **알려 둘 것** — 표대로면 관리자 콘솔에서 도는 `keys escrow-export` · `--doctor` 가 `<data>/keys` 를 읽지 못한다(설치 관리자는 --install-service 뒤에 둘을 부른다). 그 명령들이 keys 를 읽어야 하면 O13/O20 쪽에서 (a) 서비스 안에서 돌리거나 (b) 표를 바꿔야 한다 — PRD 는 c1 만 고친다.

## 8. 바깥에서 바뀌어야 할 것 (소유 밖 — 여기서는 고치지 않음)
- `installer/server/open-nvr-server.iss` PostInstall: `--install-service` 에 `--client-cidrs "<ClientCidrs>"`(Firewall=0 이면 `--no-firewall`)를 넘겨야 한다(2번).
- `apps/nvr-server/src/app/config.h`: 와치독 상한을 설정으로 두려면 키 하나(6번).
- R22.1 표 · `<data>/keys` ACL 과 관리자 콘솔 명령(escrow-export · doctor)의 충돌(7번) — PRD 소유자(c1)의 판단 필요.
