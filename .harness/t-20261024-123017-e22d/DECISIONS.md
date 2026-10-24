# 결정 기록 — Linux 이식 마무리(CI 실패 3건)

## 1. Linux 의 CPU 항목에 코어별 사용률을 넣는 모양
- options: (a) Windows 와 같은 "논리 프로세서 N개" 한 줄 뒤에 코어별 "CPU 0" · "CPU 1" … 행을 더한다 / (b) 한 행에 모두 이어 붙인다 / (c) 코어별은 빼고 Windows 와 같게만
- chosen: (a)
- why: 목표가 "전체 · 코어별" 을 요구했고, 팝업 상세(app_bar.cpp 의 표)는 행 단위로 보이므로 한 행씩이 읽기 쉽다. Windows 동작은 바꾸지 않는다는 조건 때문에 Windows 쪽에는 더하지 않았다.
- effect: Linux 팝업의 CPU 표가 코어 수만큼 길어진다. 빼려면 `local_sampler_linux.cpp` 의 `cpu()` 에서 `else` 가지를 지운다.

## 2. Linux 네트워크 사용률에 넣을 인터페이스
- options: (a) `lo` 만 뺀 모든 인터페이스 / (b) `/sys/class/net/<이름>/device` 가 있는 물리 인터페이스만
- chosen: (a)
- why: 목표가 "lo 제외" 로 정했다. 대역폭(분모)은 `/sys/class/net/<이름>/speed` 가 양수인 인터페이스만 더하므로 가상 인터페이스(docker0 · veth, speed 없음 또는 -1)는 분모에 들어가지 않는다.
- effect: Docker 컨테이너가 많이 도는 PC 에서는 veth 를 거치는 트래픽이 수신 · 송신에 겹쳐 셀 수 있다. 바꾸려면 `readNets()` 에서 `/sys/class/net/<이름>/device` 가 없는 인터페이스를 건너뛴다.

## 3. Linux 디스크 공간 행이 가리킬 곳
- options: (a) 클라이언트 데이터 폴더(`appDataDir()`, `NVR_CLIENT_DATA_DIR` 우선)가 있는 마운트 / (b) 루트 `/`
- chosen: (a)
- why: 목표가 "데이터 폴더가 있는 마운트" 로 정했다. 행 이름은 `데이터 폴더 <경로>`(Windows 는 `시스템 드라이브 C:`).
- effect: 행 이름 · 값의 대상만 다르고 형식("A / B 사용 · C 남음")은 Windows 와 같다.

## 4. onvif-sim 재부팅 중 RTSP 가 살아 있는 문제를 어디서 고치나
- options: (a) `Sim.reboot` 이 그 카메라의 송출 ffmpeg 를 직접 멈추고 mediamtx API 로 경로가 닫힌 것을 확인한 뒤 HTTP 를 닫는다 / (b) POSIX 의 `stop_proc` 를 SIGKILL 로 바꾼다 / (c) 감독 루프 주기를 줄인다
- chosen: (a)
- why: 코드로 본 원인(Linux 에서 돌려 확인하지는 못했다)은 종료 신호 종류가 아니라 순서다 — 재부팅은 HTTP 만 바로 닫고 송출은 감독 루프(0.3초 주기)가 다음 차례에 SIGTERM 으로 멈춘다. 시험은 HTTP 가 닫힌 것을 보자마자 ffprobe 를 띄우는데, Linux 는 ffprobe 가 빨리 떠서 송출이 남아 있는 틈에 DESCRIBE 가 성공한다(Windows 는 ffprobe 시작이 느려 가려졌다). (a) 는 "HTTP 가 닫혔으면 스트림도 이미 없다" 를 플랫폼과 상관없이 보장한다. 감독 루프와 엇갈려 막 멈춘 송출을 다시 띄우지 않도록 `publisher_lock` 을 더했다. 중단 시간(`reboot_s`)은 HTTP 를 닫는 때부터 다시 센다.
- effect: Windows 에서도 재부팅 시 송출 정지가 HTTP 닫힘보다 먼저 일어난다(이전에는 0.3초 안쪽 뒤). 재부팅 요청이 HTTP 를 닫기까지 송출 정지 시간(최대 수 초, 경로 확인은 5초 상한)만큼 늦어진다. 되돌리려면 `reboot()` 의 송출 정지 블록을 지운다.

## 5. POSIX `Process` 에서 로그 파일을 열지 못했을 때
- options: (a) Windows 처럼 생성자가 `runtime_error` 를 던진다 / (b) 지금처럼 조용히 넘어간다
- chosen: (a)
- why: exec 실패를 부모에 알리는 같은 파이프로 공짜로 알릴 수 있고, Windows 동작(`로그 파일 열기 실패`)과 같아진다.
- effect: 로그 폴더가 없는 경로를 넘기면 Linux 에서도 생성자가 던진다. 되돌리려면 자식의 `if (out < 0) fail(kOpenLog);` 를 지운다.
