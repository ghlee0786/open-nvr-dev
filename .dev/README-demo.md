# 데모: 실서버 + 더미 카메라 10대 + 실클라이언트 (개발용)

이 PC 에서 실제 `nvr-server`(Dev 설정) · `tools/onvif-sim` 더미 카메라 10대 · 실제 `nvr-client` 를 함께 띄워
클라이언트 그리드에서 라이브 영상을 본다. `.dev/` 는 공개 저장소에 올라가지 않는다.

## 실행

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1          # 시작
powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1 -Stop    # 모두 정리
powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1 -Reset   # data/demo/slot-00 을 지우고 처음부터
powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1 -NoClient  # 서버 · 카메라만
powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1 -Slot auto           # 다른 데모와 함께(빈 슬롯 1..49)
powershell -NoProfile -ExecutionPolicy Bypass -File .dev/run-demo.ps1 -Stop -Slot 7        # 그 슬롯 것만 정리
```

### 포트 슬롯 · 실행 폴더

한 PC 에서 데모 · `scripts/check.ps1` · `scripts/e2e.ps1` 이 여러 worktree 에서 함께 돌아도 겹치지 않게 실행마다 **포트 슬롯**을
하나 잡는다(`scripts/lib/NvrPortSlot.psm1`). 슬롯 N 은 포트 `20000 + 400N` 부터 400개, 잠금은
`%LOCALAPPDATA%\nvr-dev\port-slots\slot-NN.lock`.

- 인자 없이 띄운 데모는 늘 **슬롯 0**(포트 20000~) — 지금처럼 같은 주소로 붙는다. 슬롯 0 이 사용 중이면(데모가 이미 떠 있거나
  다른 worktree 가 슬롯 0 데모를 띄웠다) 실패하며 `-Slot auto` 또는 다른 번호를 안내한다.
- `-Slot auto` 는 빈 슬롯(1..49)을, `-Slot <N>` 은 그 슬롯을 잡는다. 환경 변수 `NVR_PORT_BASE` 가 있으면(e2e.ps1 이 띄울 때)
  그 슬롯을 물려받는다.
- 데모는 스크립트가 끝난 뒤에도 돌므로 슬롯은 숨은 **보관 프로세스**(powershell)가 쥔다. 보관 프로세스는 실행 폴더의 `pids.txt`
  에 적힌 PID(스크립트 · onvif-sim · 서버 · 클라이언트)가 모두 죽으면 스스로 끝나고, `-Stop` 이 함께 끝낸다.
- 데이터 · 로그 · `run.json` · `pids.txt` 는 슬롯마다 실행 폴더 `data/demo/slot-NN/` 에 둔다. `-Stop` · `-Reset` 은 `-Slot`
  (기본 0)의 것만 건드린다. 예전 판의 `data/demo/` 바로 아래 파일은 더 쓰지 않는다(지워도 된다).

단계(각 단계를 한국어로 출력한다):

1. `build/check/bin/Release` 의 `nvr-server.exe` · `nvr-client.exe` 를 쓴다. 없으면 구성 + Release 빌드(`-BuildDir` 로 바꿀 수 있다).
   코드를 고친 뒤에는 `scripts/check.ps1` 또는 `cmake --build build/check --config Release --target nvr-server nvr-client` 로 새로 빌드한다.
2. `onvif_sim.py setup`(반복 영상이 있으면 건너뜀) → `up --port-base <기준 포트>`(숨은 창, 10대, 멀티캐스트 없음).
   제어 API `/api/status` 의 `ready` 를 기다린다. 이 슬롯에 이미 떠 있으면 그것을 쓴다.
3. `nvr-server --config data/demo/slot-NN/nvr-server.json --data-dir data/demo/slot-NN` 시작(첫 실행이면 설정 파일을 만든다).
   설정의 `api_port` · `media_port` · `peer_port` 와 카메라 검색 대상 `onvif.discovery`
   (`{"multicast": false, "targets": ["127.0.0.1:<기준+15>"]}` — 이 슬롯의 onvif-sim 만 찾는다)는 실행마다 슬롯 것으로 맞춘다.
4. 첫 실행(서버에 카메라가 없을 때)이면: WS-Discovery 탐색(`POST /api/v1/discovery/scan`) → 카메라마다
   `POST /api/v1/discovery/probe`(127.0.0.1:<기준+20+k>, cameras.json 의 첫 계정) → 조사 결과 그대로 `POST /api/v1/cameras` →
   `PUT /cameras/{id}/recording`(continuous, 4초 세그먼트) → `PUT /api/v1/me/layout`(탭 `2×2` = 앞 4대 · `4×4` = 10대).
5. `GET /api/v1/system/health` 로 녹화 채널 수신 대수를 기다린다(최대 60초).
6. `nvr-client --server https://127.0.0.1:20000 --user ops.admin --overlay --settings-dir data/demo/slot-NN/client`
   (비밀번호는 `NVR_PASSWORD`, 지연 오버레이 켬, TLS 판이면 `--fingerprint`). 클라이언트 캐시(레이아웃 · 노드 목록)는
   설치판 · 다른 슬롯과 섞이지 않게 실행 폴더 안(`NVR_CLIENT_DATA_DIR` 도 같은 값).

PID 는 `data/demo/slot-NN/run.json` 에 남고 `-Stop` 이 그것으로 클라이언트 · 서버 · 슬롯 보관 프로세스를 끝내고
`onvif_sim.py down --port-base <기준 포트>` 를 부른다.

## 계정 · 포트 · 데이터

포트는 슬롯의 기준 포트(B = `20000 + 400N`, 인자 없는 데모는 슬롯 0 → B = 20000)에 오프셋을 더한다
(`Get-NvrPort` — 서버 · onvif-sim · e2e 가 같은 표를 쓴다). `-ApiPort` · `-MediaPort` 를 주면 그 값으로 덮어쓴다.

| 항목 | 값 |
|---|---|
| 관리자 | `ops.admin` / `Demo!2026nvr` (설정의 `bootstrap.admin_username` · `bootstrap_admin_password` 로 첫 기동 때 만든다) |
| REST | B+0 — `https://127.0.0.1:20000`(평문 판이면 http) |
| Media | B+1 — `tls://127.0.0.1:20001` · 이중화 peer B+2 |
| KEK 패스프레이즈 | `nvr-demo-passphrase`(개발용이라 설정 파일에 둔다) |
| 데이터 | `data/demo/slot-NN/`(nvr.db · recindex.db · vol0 녹화 · keys · tls · client · run.json · pids.txt) — `.gitignore` 의 `/data/` |
| 로그 | `data/demo/slot-NN/logs/nvr-server.jsonl`(단계 로그) · `server.out` · `onvif-sim.out` |
| 더미 카메라 | ONVIF B+21~B+30 · 제어 API `127.0.0.1:`B+10 · RTSP B+11 · RTP/RTCP B+12/13 · mediamtx API B+14 · WS-Discovery 유니캐스트 UDP B+15(멀티캐스트 3702 는 쓰지 않는다) — `tools/onvif-sim/cameras.json` 의 포트는 오프셋이다(`tools/onvif-sim/README.md`) |

## 확인 도구

- 창 스크린샷: `powershell -NoProfile -ExecutionPolicy Bypass -File .dev/screenshot.ps1 [-Out data/demo/shot.png]`
  (PrintWindow — 다른 창에 가려져 있어도 창 내용 그대로 찍는다).
- 재생(녹화 구간) 확인: `python .dev/check-playback.py [--slot N]` — 카메라마다 타임라인 구간 · 재생 티켓 · Media `OPEN_PLAYBACK`
  으로 키프레임 · 프레임을 받는지 본다. REST 주소 · 서버 인증서 지문은 `data/demo/slot-NN/run.json` 에서 읽는다(기본 슬롯 0).
- 카메라별 수신 단계: `GET /api/v1/cameras/{id}/diagnostics`(record · live · 사다리 단계 `live<N>` 채널).
- 탭 전환: 클라이언트에서 `Ctrl+Tab`(2×2 ↔ 4×4) 또는 탭 클릭.

## 알려진 한계

- 타일 오른쪽 위가 늘 "? 녹화 상태 모름" 이다. 실제로는 녹화 중이다(`health.recording` · `check-playback.py`). 클라이언트는
  서버의 `recording_state`(카메라 목록 필드 · SSE `GET /api/v1/events/stream`)로만 ● REC 를 켜는데, 서버에 아직 둘 다 없다
  (SSE 는 404 — 클라이언트는 그러면 SSE 를 멈추고 계속 동작한다).
- 첫 실행 클라이언트가 서버 레이아웃을 받지 못하고 "탭이 없다" 에 머문 적이 두 번 있었다(PC 가 CPU 100% 이던 때,
  한 번은 3분 넘게). 그 뒤로는 같은 조건을 10번 넘게 다시 해도 나오지 않아 원인을 찾지 못했다. 나오면 클라이언트를 다시 띄운다.
- CPU 가 바쁜 PC(빌드 · ctest 와 함께)에서는 mediamtx 응답이 늦어 카메라 연결이 몇 번 다시 시도된 뒤 붙는다.
  (mediamtx 는 인증 실패 응답을 일부러 몇 초 늦게 준다.)
- 4×4 에서 10대를 모두 소프트웨어가 아닌 D3D11VA 로 디코딩하지만, CPU 가 바쁘면 표시 fps 가 원본보다 낮아지고 "건너뜀" 이 는다.
- cam09 는 90초마다 8초 끊기도록 만든 카메라라 그 타일은 주기적으로 다시 연결된다.
- WS-Discovery 탐색은 이 슬롯의 onvif-sim 검색 포트(B+15)로만 유니캐스트로 한다 — 같은 PC 의 다른 슬롯 카메라 · LAN 의 실제
  카메라는 나오지 않는다. 탐색이 0대여도 스크립트는 주소로 직접 조사해 등록한다.
- 클라이언트는 아직 재생 · 이벤트 · 설정 화면이 없다(라이브 작업 공간만).
