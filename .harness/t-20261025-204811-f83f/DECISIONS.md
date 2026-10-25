# 결정 기록 — c06 (d) scripts · run-demo 슬롯화 · 실행 폴더 · 데스크톱 잠금

## 1. 데모(run-demo)가 슬롯을 어떻게 쥐나 — 스크립트가 끝난 뒤에도 서버 · sim 이 돈다
- options: (a) 늘 `Enter-NvrPortSlot -Keeper -WatchPidFile <data/demo/slot-NN/pids.txt>` / (b) 잠그지 않고 포트만 계산 / (c) 서버 프로세스에 잠금을 넘김(서버 코드 변경)
- chosen: (a) — 물려받은 경우(NVR_PORT_BASE 가 있음 = e2e.ps1 의 자식)만 잠그지 않는다
- why: pattern: follow-recommended · reuse — c02 가 바로 이 용도로 -Keeper 를 만들었다. (b) 는 다른 worktree 의 자동 슬롯과 겹치고, (c) 는 카드 밖이다.
- effect: pids.txt 에는 run-demo 자신 · onvif-sim · 서버 · 클라이언트 PID 가 들어가고 모두 죽으면 보관 프로세스가 스스로 끝난다. `-Stop` 은 run.json 의 keeper_pid 로 바로 끝낸다.

## 2. `-Slot auto` + 보관 프로세스 — 보관 프로세스에 줄 감시 파일 경로가 슬롯 번호에 달렸다
- options: (a) 이 프로세스에서 빈 슬롯을 잠깐 잡아 번호만 알고 놓은 뒤 그 번호로 `-Keeper -Slot N` (겹치면 다시, 5번) / (b) 1..49 를 차례로 `-Keeper -Slot N` 시도(시도마다 powershell 하나) / (c) 감시 파일을 슬롯과 무관한 곳에(실행 폴더 밖)
- chosen: (a) — run-demo.ps1 과 e2e.ps1 -Keep 이 같은 방식
- why: pattern: speed · follow-recommended — (b) 는 바쁜 PC 에서 수십 초, (c) 는 "pid 파일은 실행 폴더 아래" 에 어긋난다. 놓고 다시 잡는 사이(수백 ms)에 남이 잡으면 "사용 중" 으로 다시 고르므로 결과가 틀리지 않는다.
- effect: 공용 모듈(scripts/lib/NvrPortSlot.psm1, 카드 밖)에 "-Keeper 가 잡은 슬롯 번호로 감시 경로를 정하는" 기능(예: `-WatchPidFile` 안의 `{slot}` 자리표시)이 생기면 두 스크립트의 반복문을 그 호출 하나로 바꿀 수 있다.

## 3. e2e.ps1 의 슬롯 · 실행 폴더 — 데모 데이터는 어디에
- options: (a) 서버 · sim 데이터는 run-demo 의 실행 폴더 data/demo/slot-NN, e2e 산출물(시나리오 · client-<시나리오> · compare · results.json · pids.txt)은 data/e2e/slot-NN / (b) run-demo 에 -RunDir 인자를 새로 둬서 서버 데이터도 data/e2e/slot-NN 아래로
- chosen: (a)
- why: pattern: follow-recommended — 지금도 e2e 가 데모 데이터(data/demo)를 같이 썼고, 목표가 두 실행 폴더(data/demo/slot-NN · data/e2e/slot-NN)를 이름으로 정했다. 새 인자는 목표에 없다. 슬롯마다 DB 가 따로라 카메라가 그 슬롯 포트로 등록된다(다른 슬롯에서 재사용되지 않음).
- effect: e2e 가 자동 슬롯 N 에서 처음 돌면 그 슬롯의 데모 DB 를 새로 만든다(카메라 등록 · 레이아웃 저장 10초 안팎). e2e -Reset 은 data/demo/slot-NN 만 지운다.

## 4. e2e.ps1 -Stop — 어느 슬롯을 정리하나
- options: (a) `-Stop -Slot <N>` 필수(없으면 남은 -Keep 실행 폴더 목록을 보이고 실패) / (b) 이 worktree 의 data/e2e/slot-*/run.json 을 모두 정리
- chosen: (a)
- why: 목표의 "-Stop 은 자기 슬롯 것만" — (b) 는 같은 worktree 에서 함께 도는 다른 e2e 를 끈다.
- effect: -Keep 끝에 `정리: scripts/e2e.ps1 -Stop -Slot N` 을 알린다. -Keep 으로 남긴 서버에 다시 붙는 기능은 예전에도 없었다(먼저 -Stop).

## 5. run-demo -Stop 에 실행 기록이 없을 때 onvif-sim 을 내릴까
- options: (a) 예전처럼 `onvif_sim.py down` 을 불러 본다 / (b) 내리지 않고 명령만 안내
- chosen: (b)
- why: 슬롯은 PC 전체 것이라, 이 worktree 에 기록이 없는 슬롯 0 의 sim 은 다른 worktree 의 데모일 수 있다(그 sim 의 state.json 도 공용 nvr-deps/sim-media/run-<포트> 에 있어 down 이 그것을 끈다).
- effect: 기록이 있으면(이 worktree 의 실행) 예전처럼 다 정리한다.

## 6. .dev/check-playback.py — 고정 17080 · 평문을 어떻게
- options: (a) 기본 주소만 슬롯 0 의 B+0 으로 / (b) --slot(기본 NVR_PORT_SLOT → 0)의 data/demo/slot-NN/run.json 에서 api_base · 지문을 읽고, https · tls:// 는 그 지문으로 확인
- chosen: (b)
- why: pattern: broad — 서버가 이제 늘 TLS(REST https · Media tls://)라 (a) 만으로는 도구가 돌지 않는다. run.json 에 이미 api_base · fingerprint 가 있어 같은 규칙(실행 폴더)으로 읽으면 된다.
- effect: 지문 확인은 REST 는 시작할 때 한 번(ssl.get_server_certificate), Media 는 연결마다. 평문 판(http · tcp://)도 그대로 돈다.

## 7. scripts/check.sh(Linux CI)
- options: (a) 손대지 않음 / (b) 셸로 슬롯 잠금(flock)을 따로 구현
- chosen: (a)
- why: 목표가 "깨지지 않게만 유지". NVR_PORT_BASE 가 없어도 C++ · Python 시험은 계약 1 에 따라 스스로 블록을 잡으므로 격리된다. 셸로 같은 규칙을 다시 짜면 네 번째 구현이 된다(pattern: reuse).
- effect: Linux 에서는 check.sh 가 슬롯 0..49 의 블록을 자동으로 쓴다. 필요하면 pwsh 로 NvrPortSlot.psm1 을 불러 NVR_PORT_BASE 를 넘기는 한 줄을 더할 수 있다.

## 8. check-playback 의 Media 연결 — 서버가 tls:// 로 알리지만 평문으로 연다
- options: (a) tls:// 면 TLS 만(지금 서버에서는 10대 모두 실패) / (b) TLS 핸드셰이크 전에 닫히면(SSLEOFError) 평문으로 다시 붙고 그 사실을 출력
- chosen: (b)
- why: pattern: verify — 슬롯 0 데모에서 확인: `openssl s_client -connect 127.0.0.1:20001` 은 핸드셰이크 전에 EOF, 같은 포트에 평문 HELLO 를 보내면 ERROR(unauthorized) 프레임이 온다. REST(20000)는 TLS 1.2 로 잘 붙는다. 서버 `media-endpoint` 는 `tls://127.0.0.1:20001` 을 돌려준다(apps/nvr-server/src/app/server.cpp:211).
- effect: 도구는 지금 서버로 재생 10/10 을 확인한다. **카드 밖에서 고쳐야 할 것**: apps/nvr-server 의 Media 리스너가 TLS 를 켜지 않은 채 media_url 만 `tls://` 로 알리는 불일치(server.cpp 의 media_url · MediaDeps.tls 연결). 서버가 고쳐지면 (b) 의 평문 재시도는 쓰이지 않는다.

## 9. e2e.ps1 빌드 — 프리셋 생성기가 이 PC 에 없다(VS 2022 고정, 설치는 VS 2026)
- options: (a) CMakePresets.json 을 고친다(카드 밖) / (b) e2e.ps1 이 check.ps1 · run-demo.ps1 과 같은 Find-Generator 로 `cmake --preset e2e -G <생성기>` (캐시 생성기가 다르면 --fresh)
- chosen: (b)
- why: pattern: reuse — 같은 함수가 이미 두 스크립트에 있다. 목표의 완료 조건(e2e s1-smoke 통과)을 이 PC 에서 확인하려면 필요했다.
- effect: VS 2022 가 있는 PC 는 그대로. 프리셋 쪽에서 생성기를 고치면 e2e.ps1 의 -G 는 같은 값이라 해가 없다.
