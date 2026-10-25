# 클라이언트 헤디드 E2E

실제 nvr-server(Dev 설정) + 더미 카메라 10대(onvif-sim) + 실제 nvr-client 창을 띄우고, 클라이언트 안에 넣은 **시험 드라이버**에 줄 단위 JSON 명령을 보내 화면을 조작 · 확인하는 시험이다. 화면 카드는 시나리오를 `scenarios/` 에 더하고, 같은 크기로 찍은 클라이언트 스크린샷과 와이어프레임 캔버스 렌더를 나란히 놓은 비교 이미지를 `data/e2e/compare/` 에 남긴다.

실제 창 · 마우스를 쓰므로 `scripts/check.ps1` 에는 들어가지 않는다. 드라이버 자체(명령 파서 · find/click/state …)는 `tests/e2e_driver/` 에서 offscreen 으로 늘 시험된다.

## 실행

```powershell
# 빌드(e2e 프리셋) → 서버 · 카메라 → 시나리오 전부 → 결과 표 → 정리
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1

# 일부만 · 빌드 건너뛰기 · 데모 데이터 처음부터
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Scenario "apps/nvr-client/e2e/scenarios/s1-*.json" -NoBuild
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Reset

# 끝나도 서버 · 카메라를 두기(-Keep) · 남은 것 정리(-Stop)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Keep
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e.ps1 -Stop
```

- 빌드: `cmake --preset e2e` · `cmake --build --preset e2e` — `build/e2e`, Release, `NVR_E2E_DRIVER=ON`(드라이버가 들어간 nvr-client). 다른 빌드(`dev` · `release` · `scripts/check.ps1`)의 nvr-client 에는 드라이버 코드도 `--e2e-port` 인자도 없다.
- 서버 · 카메라: `.dev/run-demo.ps1 -BuildDir build/e2e -NoClient` — REST · Media 포트는 실행마다 빈 포트(포트 0 으로 열어 OS 가 고른 번호)를 골라 넘긴다(여러 작업이 함께 돌려도 겹치지 않게, 고정하려면 `-ApiPort` · `-MediaPort`). 데이터는 데모와 같은 `data/demo`.
- 서버가 TLS 판(서버 보안 2차 — REST https · Media tls)이면 개발 판 서버가 첫 실행 때 `data/demo/tls/active.pem` 에 자체 서명 인증서를 만든다. 데모 스크립트는 그 인증서의 지문으로만 자기 REST 호출을 믿고, SHA-256 지문을 `data/demo/run.json` 의 `fingerprint` 에 남겨 클라이언트에 `--fingerprint` 로 준다. 평문 판은 지금처럼 http 로 돈다.
- 클라이언트: 시나리오마다 새로 띄운다 — `nvr-client --server <REST 주소> --e2e-port <빈 포트>`(사용자 · 비밀번호는 주지 않으므로 로그인 대화 상자부터 시작한다). 캐시 · 설정은 `data/e2e/<시나리오>/client`.
- 결과: 시나리오마다 통과/실패 · 걸린 시간 · 진행한 단계 · 실패 이유를 표로 보이고 `data/e2e/results.json` 에 남긴다. 하나라도 실패하면 종료 코드 1. 실패한 순간의 창은 `data/e2e/<시나리오>/failure.png`.
- 실제 창이 화면에 보여야 한다(끌기는 실제 마우스를 움직인다). 도는 동안 마우스 · 키보드를 건드리지 않는다.

## 시나리오 JSON

`scenarios/<이름>.json` — 파일 이름이 시나리오 이름이다(산출물 폴더 `data/e2e/<이름>/`).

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
| `steps[].pause` | 그 단계 앞에서 기다릴 ms. `cmd` 없이 `pause` 만 있어도 된다. |
| `steps[].note` | 진행 표시에 붙는 설명(드라이버로 보내지 않는다). |
| `compare[]` | 모든 단계가 통과하면 `scripts/e2e-compare.ps1 -Board <board> -Client data/e2e/<이름>/<image>` 로 `data/e2e/compare/<이름>-<board>.png` 를 만든다. |
| `client_args` | 클라이언트에 더 줄 인자(선택). |

문자열 안의 `${user}` · `${password}`(데모 관리자) · `${server}`(REST 주소) · `${out}`(산출물 폴더) · `${root}`(저장소)는 실행할 때 바뀐다. `grab` 의 상대 `path` 는 산출물 폴더 기준이다.

## 드라이버 명령

127.0.0.1 전용 TCP, 한 줄 = JSON 하나. 요청에 `id` 를 넣으면 응답에 그대로 온다. 응답은 `{"id": …, "ok": true, …}` 또는 `{"id": …, "ok": false, "error": "…"}`. 한 연결의 명령은 앞의 것이 답한 뒤에 처리된다.

위젯은 **objectName 으로만** 찾는다 — 모든 최상위 창과 그 자식 중 이름이 같은 것, 여럿이면 보이는 것 먼저. 화면 최상위 = 화면 ID(`S4`), 요소 = 요소 ID(`S4-03`), 타일 상태는 속성 `tileState`(`T0`…`T13`).

| 명령 | 필드 | 하는 일 · 응답 |
|---|---|---|
| `find` | `objectName` | 찾으면 상태(아래 `state` 와 같다) + `count`(같은 이름 수). 없으면 실패. |
| `click` · `dblclick` · `rightclick` | `objectName` | 위젯 가운데를 누른다(체크 상자 · 라디오는 표시 + 글자 영역). 보이지 않거나 꺼져 있으면 실패. |
| `type` | `text`, `objectName`? | 그 위젯에 포커스를 주고 글자를 친다(한글 됨). `objectName` 이 없으면 지금 포커스 위젯. |
| `key` | `seq`, `objectName`? | `QKeySequence` 글자(`Return` · `Ctrl+Shift+F` · `F11`). 단축키도 이것으로. |
| `drag` | `from`, `to` | `from` 가운데에서 눌러 `to` 가운데에서 놓는다. Windows 실제 창에서는 실제 마우스(SendInput)로 — 카메라 트리 → 그리드 같은 끌어 놓기(QDrag)가 그대로 돈다. 응답 `native`. |
| `wait` | `objectName`, `property`?, `value`?, `timeout_ms`? | 조건이 맞을 때까지 기다린다(50ms 마다, 기본 5000ms). `property` 가 없으면 보일 때까지, `value` 가 없으면 `true`. `property` 는 `visible` · `enabled` · `text` 또는 Qt 속성 이름(`tileState` …). `"property": "visible", "value": false` 는 사라질 때(지워진 것 포함)도 맞다. 응답에 `elapsed_ms`. |
| `grab` | `objectName` 또는 `"window": true`, `path` | 위젯(또는 주 창 내용)을 PNG 로. 응답 `path` · `width` · `height` · `dpr`. 화면 배율은 PNG 해상도(96 dpi × 배율)로도 남아 비교 스크립트가 읽는다. |
| `state` | `objectName` | `class` · `objectName` · `visible` · `enabled` · `geometry`([x, y, w, h], 창 기준) · `text` · `checked`(체크 가능한 단추) · 동적 속성 전부(`tileState` …). |
| `invoke` | `intent`, `args`? | `ScreenHost::invoke(intent, args)` — 화면끼리 여는 의도(`playback.open` …). 응답 `known`(등록된 의도인가). 시각은 UTC μs 수, 카메라는 서버 camera id. |

클릭 · 키 · 끌기 · invoke 는 입력을 넣기 직전에 답한다(그 입력이 모달 창 · 메뉴를 열어도 다음 명령을 받을 수 있게). 결과를 확인하려면 다음 단계에서 `wait` 를 쓴다.

손으로 보내 보기:

```powershell
$c = New-Object Net.Sockets.TcpClient "127.0.0.1", 17190  # e2e.ps1 -DriverPort 17190 -Keep 으로 띄웠을 때
$w = New-Object IO.StreamWriter $c.GetStream(); $r = New-Object IO.StreamReader $c.GetStream()
$w.WriteLine('{"id":1,"cmd":"state","objectName":"statusConnection"}'); $w.Flush(); $r.ReadLine()
```

## 비교 이미지

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/e2e-compare.ps1 -Board S1 -Client data/e2e/s1-smoke/window.png
```

- `-Board` 는 `canvas.json` 의 아트보드 — 파일 이름(`Main`) 또는 제목의 화면 ID(`S1` · `SB3` · `Tile`).
- 캔버스를 클라이언트 스크린샷과 **같은 논리 크기 · 배율**로 헤드리스 Chrome(없으면 Edge)에서 그려 왼쪽(캔버스) · 오른쪽(클라이언트)으로 붙인다. 결과 `data/e2e/compare/<보드>.png`(시나리오에서는 `<이름>-<보드>.png`) 와 캔버스만 찍은 `…-canvas.png`.
- 캔버스는 처음 상태 한 장이다. 다른 상태는 `-State '{"theme":"light"}'` 처럼 덮어쓴다. `-Client` 를 빼면 캔버스만 `canvas.json` 크기로 그린다.
- 캔버스 런타임(support.js)이 저장소에 없어 `scripts/e2e/dc-render.js` 가 필요한 만큼(`{{…}}` · `sc-if` · `sc-for` · `dc-import`)만 따라 한다. 웹 글꼴을 받지 못하면 시스템 글꼴로 그린다.
