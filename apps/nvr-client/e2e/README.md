# 클라이언트 헤디드 E2E

실제 nvr-server(Dev 설정) + 더미 카메라 10대(onvif-sim) + 실제 nvr-client 창을 띄우고, 클라이언트 안에 넣은 **시험 드라이버**에 줄 단위 JSON 명령을 보내 화면을 조작 · 확인하는 시험이다. 화면 카드는 시나리오를 `scenarios/` 에 더하고, 같은 크기로 찍은 클라이언트 스크린샷과 와이어프레임 캔버스 렌더를 나란히 놓은 비교 이미지를 `data/e2e/compare/` 에 남긴다.

실제 서버 · 카메라 · 창을 띄우므로 `scripts/check.ps1` 에는 들어가지 않는다. 드라이버 자체(명령 파서 · find/click/state …)는 `tests/e2e_driver/` 에서 offscreen 으로 늘 시험된다.

## 실행

```powershell
# 빌드(e2e 프리셋) → 서버 · 카메라 → 시나리오 전부 → 결과 표 → 정리
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1

# 일부만 · 빌드 건너뛰기 · 데모 데이터 처음부터
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Scenario "apps/nvr-client/e2e/scenarios/s1-*.json" -NoBuild
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Reset

# 끝나도 서버 · 카메라를 두기(-Keep — 끝에 슬롯 번호를 알린다) · 남은 것 정리(-Stop -Slot <그 번호>)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Keep
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Stop -Slot 7

# 헤드리스(offscreen) — 슬롯마다 나눠 동시에(쉼표로 여럿) · 증빙 폴더 · needs_focus 만 마지막에 헤디드
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -NoBuild -Headless -Scenario "apps/nvr-client/e2e/scenarios/s0-*.json,apps/nvr-client/e2e/scenarios/s1-*.json" -EvidenceDir results/e2e/run-a
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -NoBuild -FocusOnly -EvidenceDir results/e2e/focus
```

- `-Headless`: 클라이언트를 `QT_QPA_PLATFORM=offscreen` 으로 띄운다 — 창 · 안내 창이 화면에 뜨지 않아 사용자 화면을 쓰지 않고, 슬롯마다 여러 실행을 함께 돌려도 된다. `needs_focus` 시나리오는 「건너뜀」(헤디드 `-FocusOnly` 로 따로).
- **증빙 가림 규칙(실행기 · 총괄 U-053):** 캡처는 ① 드라이버 grab 이 실행기의 `$maskNames`(objectName) 위젯 자리를 늘 검게, `$maskWords`(데모 계정 · 이 PC 이름)가 글에 든 글 위젯을 검게 칠하고 ② `scripts/e2e/redact.ps1` 이 OCR 로 계정 · IP · 대역(`a.b.c.0/24`) · URL · MAC 줄을 한 번 더 칠한다. **새 화면 캡처가 생기면 IP · 대역 · 호스트 이름 · 계정이 들어가는 위젯을 먼저 찾아(소스의 `machineHostName` · NIC · 주소 표시) `$maskNames` 에 넣는다** — OCR 은 놓칠 수 있다(지금 목록: S1-18-since · S16-05-label · S8-03 · S8-04-empty-sub · S12-01-temp-password — 비밀번호 · 임시 비밀번호 값도 같은 길).
- `-EvidenceDir <폴더>`(저장소 기준 또는 절대 경로): 시나리오마다 `<폴더>/<시나리오>/` 에 `scenario.json`(치환 전 — 비밀번호 없음) · `result.json`(결과 · `exit_code` 0 통과/1 실패/3 건너뜀 · 시작 · 끝 시각) · `step-NN.png`(단계마다 `all_windows` grab — 소유 대화 상자까지) · 시나리오의 grab · `failure.png` · 클라이언트 로그, 폴더에 `junit.xml` · `summary.json` · `server-logs/`. 캡처는 `scripts/e2e/redact.ps1`(Windows OCR)로 계정 · IP · URL · MAC 으로 읽히는 줄을 검게 칠한 사본만 넣고, 가리지 못한 캡처(OCR 실패 · 칠해도 남음)는 넣지 않고 `captures_not_masked_dropped` 에 이름만 남긴다. 로그도 같은 것을 글자로 바꾼 사본만.

- 포트 슬롯: 시작할 때 빈 포트 슬롯(1..49, `scripts/lib/NvrPortSlot.psm1`)을 하나 잡고 환경 변수 `NVR_PORT_BASE` 로 데모 스크립트 · 서버 · onvif-sim · 클라이언트에 물려준다 — 여러 worktree 에서 E2E 를 함께 돌려도 포트 · 폴더가 겹치지 않는다. 슬롯 N 의 기준 포트 B = `20000 + 400N`. `-Slot <N>` 으로 정할 수 있고, `NVR_PORT_BASE` 가 이미 있으면 그것을 쓴다. 보통은 이 스크립트 프로세스가 슬롯 잠금을 쥐고(끝나거나 죽으면 OS 가 푼다), `-Keep` 이면 숨은 보관 프로세스가 쥐어 실행 폴더의 `pids.txt`(스크립트 · 서버 · onvif-sim)가 모두 죽거나 `-Stop -Slot <N>` 이 끝낼 때까지 남는다.
- 빌드: `cmake --preset e2e` · `cmake --build --preset e2e` — `build/e2e`, Release, `NVR_E2E_DRIVER=ON`(드라이버가 들어간 nvr-client). 다른 빌드(`dev` · `release` · `scripts/check.ps1`)의 nvr-client 에는 드라이버 코드도 `--e2e-port` 인자도 없다.
- 서버 · 카메라: `.dev/run-demo.ps1 -BuildDir build/e2e -NoClient` — 슬롯을 물려받아 REST B+0 · Media B+1 · peer B+2 · onvif-sim B+10~ (카메라 k 는 B+20+k)로 띄운다(`-ApiPort` · `-MediaPort` · `-DriverPort` 를 주면 덮어쓴다). 서버의 카메라 검색은 멀티캐스트 없이 이 슬롯의 onvif-sim 검색 포트(B+15)로만 하므로 다른 실행의 카메라가 섞이지 않는다. 데이터는 `data/demo/slot-NN`.
- 서버가 TLS 판(서버 보안 2차 — REST https · Media tls)이면 개발 판 서버가 첫 실행 때 `data/demo/slot-NN/tls/active.pem` 에 자체 서명 인증서를 만든다. 데모 스크립트는 그 인증서의 지문으로만 자기 REST 호출을 믿고, SHA-256 지문을 `data/demo/slot-NN/run.json` 의 `fingerprint` 에 남겨 클라이언트에 `--fingerprint` 로 준다. 평문 판은 http 로 돈다.
- 클라이언트: 시나리오마다 새로 띄운다 — `nvr-client --server <REST 주소> --e2e-port <B+3> --settings-dir data/e2e/slot-NN/client-<시나리오>`(사용자 · 비밀번호는 주지 않으므로 로그인 대화 상자부터 시작한다). 설정 폴더는 시나리오마다 비우고 시작한다(`NVR_CLIENT_DATA_DIR` 도 같은 값).
- 시나리오마다 새 데이터 폴더 · 새 서버: 실행기는 시나리오마다 `.dev/run-demo.ps1 -Reset`(두 노드 시나리오는 `-Cluster -Reset`)으로 띄우고 끝나면 내린다 — 앞 시나리오가 남긴 상태(닫은 탭 · 쌓인 이벤트 · 장애 조치로 죽인 노드)가 다음 시나리오로 번지지 않는다(시나리오마다 서버 · 카메라 등록 시간이 더 든다).
- 결과(실행 폴더 `data/e2e/slot-NN/`): 시나리오마다 통과/실패 · 걸린 시간 · 진행한 단계 · 실패 이유를 표로 보이고 `results.json` 에 남긴다. 하나라도 실패하면 종료 코드 1. 산출물은 `<시나리오>/`, 실패한 순간의 창은 `<시나리오>/failure.png`, 비교 이미지는 `compare/`.
- 드라이버 입력은 위젯에 직접 보내는 Qt 이벤트라 OS 마우스 · 키보드 · 포커스를 쓰지 않는다 — 다른 창에 가려지거나 E2E 가 여럿 함께 돌아도 된다. 창 단축키(QShortcut · QAction — Qt 의 활성 창을 본다)를 쓰는 시나리오만 `"needs_focus": true` 로 표시하고, 그 시나리오는 PC 전체 데스크톱 잠금(`%LOCALAPPDATA%\nvr-dev\desktop.lock`, `Enter-NvrDesktopLock`) 안에서 하나씩 돈다(잠금을 기다리는 동안 `needs_focus — 데스크톱 잠금을 기다린다`). 그 시나리오가 도는 동안은 마우스 · 키보드를 건드리지 않는다.

## 시나리오 JSON

`scenarios/<이름>.json` — 파일 이름이 시나리오 이름이다(산출물 폴더 `data/e2e/slot-NN/<이름>/`).

```json
{
  "name": "s1-smoke",
  "description": "로그인 → 라이브 → 그리드 grab",
  "client_args": ["--overlay"],
  "steps": [
    { "note": "로그인 대화 상자", "cmd": "wait", "objectName": "loginUser", "timeout_ms": 30000 },
    { "cmd": "type", "objectName": "loginUser", "text": "${user}" },
    { "cmd": "key", "objectName": "loginPassword", "seq": "Return" },
    { "cmd": "state", "objectName": "liveTabs", "expect": { "visible": true } },
    { "note": "영상이 그려질 때까지", "pause": 8000 },
    { "cmd": "grab", "window": true, "path": "window.png" }
  ],
  "compare": [{ "board": "S1", "image": "window.png" }]
}
```

| 필드 | 뜻 |
|---|---|
| `steps[]` | 차례로 실행한다. 하나라도 실패(`ok: false` · `expect` 불일치 · 시간 초과)하면 그 시나리오는 실패하고 나머지 단계는 건너뛴다. |
| `steps[].cmd` 와 그 필드 | 드라이버로 그대로 보낸다(아래 명령 표). |
| `steps[].expect` | 응답의 필드와 글자로 비교한다(`true` 와 `"true"` 는 같다). 예: `{ "tileState": "T1", "enabled": true }` |
| `steps[].expect_prefix` | `expect` 와 같되 응답 필드가 그 글로 **시작**하면 맞다(예: `{ "text": "자동 저장됨" }` — 「자동 저장됨 14:03」). |
| `steps[].expect_match` | `expect` 와 같되 응답 필드(글)가 그 .NET 정규식에 **맞으면** 맞다(대소문자 구분 · 앵커는 직접, 예: `{ "cellText": "^\d+ ms$" }` — 「57 ms」). |
| `steps[].client` | `"new"` — 지금 클라이언트를 닫고 **새 프로필**(설정 · 캐시 폴더 `client-<이름>-<n>`)로 같은 서버에 다시 띄운다(SB2 다른 PC 복원). 다음 단계는 로그인부터. 로그는 `client-<n>.stdout.log` · `client-<n>.stderr.log`. |
| `steps[].pause` | 그 단계 앞에서 기다릴 ms. `cmd` 없이 `pause` 만 있어도 된다. |
| `steps[].note` | 진행 표시에 붙는 설명(드라이버로 보내지 않는다). |
| `steps[].overlay` | 그 단계부터 화면 위쪽 가운데에 띄울 안내 글(`scripts/e2e/overlay.ps1` — 늘 위 · 클릭 통과 · 포커스를 빼앗지 않음, 드라이버로 보내지 않는다). 시나리오가 끝나면 닫는다. `grab` 은 위젯을 그리므로 안내 창은 찍히지 않는다. |
| `compare[]` | 모든 단계가 통과하면 `scripts/e2e-compare.ps1 -Board <board> -Client data/e2e/slot-NN/<이름>/<image>` 로 `data/e2e/slot-NN/compare/<이름>-<board>.png` 를 만든다. |
| `client_args` | 클라이언트에 더 줄 인자(선택). |
| `server` | `"empty"` 이면 빈 서버로 시작한다(`.dev/run-demo.ps1 -Empty` — 관리자 계정 · 더미 카메라는 있고, 카메라 등록 · 레이아웃 저장은 안 함). 첫 설치 → 카메라 등록(SB1) 같은 흐름. 없으면 카메라 10대 · 레이아웃 두 탭이 든 데모. |
| `events` | `"quiet"` 이면 더미 카메라 자동 이벤트를 서버 구독 전에 끄고, 구독 뒤 쌓인 메시지를 서버가 다 가져가 3초 동안 새 이벤트가 없을 때 시작한다(`.dev/run-demo.ps1 -QuietEvents` · onvif-sim 상태 `events_pending` · `events_quiet_s`). 이벤트 상태(T3)가 타일 상태 단언을 가리지 않게 — 이벤트 표시를 보는 시나리오에는 쓰지 않는다. |
| `cameras` | `"real"` 이면 onvif-sim 대신 `<nvr-deps>/cameras.local.json`(저장소 밖)의 실 카메라로 데모를 띄운다(`.dev/run-demo.ps1 -RealCameras [-CameraList <목록>]` — 등록은 `scripts/real-camera-smoke.ps1` 과 같은 `scripts/e2e/realcam.ps1`, 2×2 · 4×4 탭에 앞에서부터). 계정은 메모리로만 서버 REST 에 넘기고 로그 · 증빙 · 명령줄 · 시나리오에 쓰지 않는다 — 데모 끝에 데모 폴더에 비밀번호가 글자 그대로 있으면 멈춘다. 카메라 주소는 증빙 가림 낱말에 자동으로 들어간다. PTZ 카메라는 데모 5/6 에서 읽기 → 움직임 → 원래 값 되돌림 → 다시 읽기(설정 쓰기 없음). 시나리오의 `sim` 단계는 쓰지 않는다. 자동 가림은 카메라 주소(host)뿐 — 실 카메라 MAC · 일련번호 · 멀티캐스트로 잡히는 LAN 의 다른 장치는 가리지 않으니, real 시나리오는 그 값이 보이는 화면(카메라 조사 · 장치 정보 · 검색 결과)을 찍지 않거나 `redact_names` 로 가리고, 프레임 검사 때 MAC · 일련번호도 본다(t183 U-075 MINOR ①). 자가 시험 `scripts/e2e/realcam-selftest.ps1`. |
| `skip` | 돌리지 않을 사유(예: 「범위 밖 — U-044 ③」) — 있으면 그 시나리오는 사유와 함께 「건너뜀」(종료 코드에 안 셈 · 증빙 result.json exit_code 3). |
| `needs_focus` | `true` 면 진짜 OS 포커스 · 활성 창이 있어야 하는 시나리오(창 단축키) — 데스크톱 잠금 안에서 하나씩 돈다(선택, 기본 `false`). |
| `requires` | `{"nodes": 2, "witness": true}` 이면 두 노드 + 증인에서 돈다 — 한 노드 시나리오가 끝난 뒤 `.dev/run-demo.ps1 -Cluster` 로 다시 띄운다(A = REST B+0 · Active 우선, B = B+4 · peer B+6, 증인 peer B+7, 시험 PKI 로 두 노드가 같은 REST 인증서). 이 PC 에 갖춰지지 않았을 때(run-demo -Cluster 종료 코드 3 — TLS 판 · python cryptography 없음)만 **건너뜀**이고, 증인 · B 가 끝남 · A 가 Active 가 되지 않음 · 인증서 넣기 실패는 실패. 클라이언트는 `--server` A 로 시작한다(B 는 로그인 응답의 `cluster.nodes`). 치환 `${node_a_api}` · `${node_b_api}`. |
| `steps[].cluster` | 실행기가 하는 노드 단계(드라이버로 보내지 않는다): `kill-active`(지금 Active 강제 종료 · 시각 `kill-active`) · `kill` + `node: "a"\|"b"`(시각 `<node>/kill`) · `start` + `node`(같은 설정 · 데이터 폴더 · 포트로 되살림, 시각 `<node>/start`) · `wait-active` + `node` + `timeout_ms`(로그 `cluster.state` 가 active 가 될 때까지 — 그 노드가 `cluster.promote_blocked` 를 남기면 실패) · `switchover`(Active 에서 `POST /cluster/switchover`). |
| `steps[].skip` | 그 단계만 돌리지 않을 사유(예: 「범위 밖 — U-046 북마크 뺌」) — 결과 `건너뛴단계` · 증빙 result.json `skipped_steps` 에 남는다. 시나리오 판정에는 넣지 않는다. |
| `steps[].sim` | 더미 카메라 제어(드라이버로 보내지 않는다): `"<카메라 id>/<동작>"`(예: `cam01/pause` · `cam01/resume`) → 이 슬롯 onvif-sim 제어 API(B+10) `POST /api/cameras/<id>/<동작>`. 실패하면 그 단계가 실패. |
| `steps[].sim_get` | 더미 카메라 상태 확인(드라이버로 보내지 않는다): `"<카메라 id>"` → `GET /api/cameras/<id>` 의 `ptz_position`(「x,y,z」) · `ptz_presets`(「토큰,…」)를 그 단계의 `expect` · `expect_match` 와 견준다 — 맞을 때까지 `timeout_ms`(기본 5000) 동안 다시 읽는다. PTZ 명령이 카메라에 닿았는지 본다(s1-live-ptz). |
| `steps[].budget_from` · `budget_ms` | 그 단계가 끝난 시각 − `budget_from` 시각이 `budget_ms` 를 넘으면 실패(예: `kill-active` → 첫 프레임 ≤ 10500 ms, R7.6). 잰 값은 결과 표 `측정` 칸. |

문자열 안의 `${user}` · `${password}`(데모 관리자) · `${server}`(REST 주소) · `${out}`(산출물 폴더) · `${root}`(저장소)와 슬롯 포트 `${port_base}`(기준 포트 B) · `${sim_rtsp_port}`(onvif-sim RTSP, B+11) · `${sim_camera_port_<k>}`(`tools/onvif-sim/cameras.json` 의 k 번째 카메라 ONVIF 포트, 1부터 — cam01 은 `${sim_camera_port_1}` = B+21)는 실행할 때 바뀐다. 포트를 숫자로 적지 않는다(슬롯마다 다르다). `grab` 의 상대 `path` 는 산출물 폴더 기준이다.

## 드라이버 명령

127.0.0.1 전용 TCP, 한 줄 = JSON 하나. 요청에 `id` 를 넣으면 응답에 그대로 온다. 응답은 `{"id": …, "ok": true, …}` 또는 `{"id": …, "ok": false, "error": "…"}`. 한 연결의 명령은 앞의 것이 답한 뒤에 처리된다.

위젯은 **objectName 으로만** 찾는다 — 모든 최상위 창과 그 자식 중 이름이 같은 것, 여럿이면 보이는 것 먼저. 화면 최상위 = 화면 ID(`S4`), 요소 = 요소 ID(`S4-03`), 타일 상태는 속성 `tileState`(`T0`…`T13`).

| 명령 | 필드 | 하는 일 · 응답 |
|---|---|---|
| `find` | `objectName` | 찾으면 상태(아래 `state` 와 같다) + `count`(같은 이름 수). 없으면 실패. |
| `click` · `dblclick` · `rightclick` | `objectName` | 위젯 가운데를 누른다(체크 상자 · 라디오는 표시 + 글자 영역). 보이지 않거나 꺼져 있으면 실패. |
| `type` | `text`, `objectName`? | 그 위젯에 포커스를 주고 글자를 친다(한글 됨). `objectName` 이 없으면 지금 포커스 위젯. |
| `key` | `seq`, `objectName`? | `QKeySequence` 글자(`Return` · `Ctrl+Shift+F` · `F11`). 단축키도 이것으로. |
| `drag` | `from`, `to` | `from` 가운데에서 눌러 `to` 가운데에서 놓는다 — 위젯에 직접 보내는 Qt 이벤트. QDrag 를 쓰는 원천(카메라가 있는 타일 · 카메라 트리 등)은 원천이 만들 MIME 을 놓을 곳에 직접 놓는다(QDragEnter/Move/Drop, 응답 `drop: true`). 응답 `native` 는 늘 `false`. |
| `wait` | `objectName`, `property`?, `value`?, `timeout_ms`? | 조건이 맞을 때까지 기다린다(50ms 마다, 기본 5000ms). `property` 가 없으면 보일 때까지, `value` 가 없으면 `true`. `property` 는 `visible` · `enabled` · `text` 또는 Qt 속성 이름(`tileState` …). `"property": "visible", "value": false` 는 사라질 때(지워진 것 포함)도 맞다. 속성이 목록(`tileStates`)이고 `value` 가 글 하나면 「그 목록에 들어 있음」(목록을 기대하면 통째로 같음). 속성이 글 하나(대표 `tileState`)이고 `value` 가 목록이면 「그 중 하나와 같음」(예: `["T1", "T3", "T3s"]` = 영상이 나오는 대표 상태). 응답에 `elapsed_ms`. |
| `grab` | `objectName` 또는 `"window": true`, `path`, `all_windows`? | 위젯(또는 주 창 내용)을 PNG 로. `"window": true, "all_windows": true` 면 보이는 최상위 창(소유 대화 상자 · 팝업 — 주 창 grab 에는 빠진다)을 화면 자리대로 겹쳐 한 그림에(원점 = 모든 창을 감싼 사각형 왼쪽 위, 모달 · 팝업이 맨 위) — 응답 `windows`[{objectName, title, rect(그림 안 논리 좌표)}]. 응답 `path` · `width` · `height` · `dpr`. 화면 배율은 PNG 해상도(96 dpi × 배율)로도 남아 비교 스크립트가 읽는다. |
| `state` | `objectName`, `cell`? | `class` · `objectName` · `visible` · `enabled` · `geometry`([x, y, w, h], 창 기준) · `text` · `checked`(체크 가능한 단추) · 동적 속성 전부(`tileState` …). · `"cell": [행, 열]` 이면 항목 보기(표 · 목록)의 그 칸 DisplayRole 글을 `cellText` 로(맨 위 행만 — 트리의 자식 행은 못 고른다 · 없는 칸 · 항목 보기가 아니면 실패). |
| `invoke` | `intent`, `args`? | `ScreenHost::invoke(intent, args)` — 화면끼리 여는 의도(`playback.open` …). 응답 `known`(등록된 의도인가). 시각은 UTC μs 수, 카메라는 서버 camera id. |

클릭 · 키 · 끌기 · invoke 는 입력을 넣기 직전에 답한다(그 입력이 모달 창 · 메뉴를 열어도 다음 명령을 받을 수 있게). 결과를 확인하려면 다음 단계에서 `wait` 를 쓴다.

손으로 보내 보기:

```powershell
$c = New-Object Net.Sockets.TcpClient "127.0.0.1", 20803  # 드라이버 포트 = 슬롯 기준 + 3(이 예는 슬롯 2) — 시나리오가 도는 동안
$w = New-Object IO.StreamWriter $c.GetStream(); $r = New-Object IO.StreamReader $c.GetStream()
$w.WriteLine('{"id":1,"cmd":"state","objectName":"statusConnection"}'); $w.Flush(); $r.ReadLine()
```

## 비교 이미지

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board S1 -Client data/e2e/slot-01/s1-smoke/window.png
```

- `-Board` 는 `canvas.json` 의 아트보드 — 파일 이름(`Main`) 또는 제목의 화면 ID(`S1` · `SB3` · `Tile`).
- 캔버스를 클라이언트 스크린샷과 **같은 논리 크기 · 배율**로 헤드리스 Chrome(없으면 Edge)에서 그려 왼쪽(캔버스) · 오른쪽(클라이언트)으로 붙인다. 결과 `data/e2e/compare/<보드>.png`(포트 슬롯 안 — e2e.ps1 의 자식 · `NVR_PORT_SLOT` 이 있으면 `data/e2e/slot-NN/compare/`, 시나리오에서는 `<이름>-<보드>.png`) 와 캔버스만 찍은 `…-canvas.png`. 임시 페이지 · 헤드리스 브라우저 프로필은 실행마다 따로 만들고 지운다(함께 돌아도 된다).
- 캔버스는 처음 상태 한 장이다. 다른 상태는 `-State '{"theme":"light"}'` 처럼 덮어쓴다. `-Client` 를 빼면 캔버스만 `canvas.json` 크기로 그린다.
- 캔버스 런타임(support.js)이 저장소에 없어 `scripts/e2e/dc-render.js` 가 필요한 만큼(`{{…}}` · `sc-if` · `sc-for` · `dc-import`)만 따라 한다. 웹 글꼴을 받지 못하면 시스템 글꼴로 그린다.
