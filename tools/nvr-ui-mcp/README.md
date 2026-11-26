# nvr-ui MCP — 네이티브 nvr-client 창을 에이전트가 보고 조작한다

Playwright MCP 는 브라우저 전용이라 Qt 네이티브 창(nvr-client)을 다루지 못한다. 이 도구는 같은 방식(접근성 트리 snapshot → ref 로 click · type → screenshot)을 **Windows UI Automation(UIA)** 으로 한다. Qt 는 위젯을 UIA 로 내보내고, 위젯의 `objectName` 이 AutomationId 끝 조각으로 보인다(`…MainWindow.appBar.ws_live` → `ws_live`).

- 클라이언트가 **시험 드라이버**가 든 빌드(e2e 프리셋, `NVR_E2E_DRIVER=ON` — [apps/nvr-client/e2e/README.md](../../apps/nvr-client/e2e/README.md))면 type · key · drag · state 는 드라이버를 먼저 쓴다. 일반 빌드에서도 UIA 만으로 보기 · 클릭 · 입력이 된다.
- 표준 MCP stdio 서버(줄 단위 JSON-RPC 2.0, 표준 라이브러리로 직접 구현) + 같은 기능의 CLI. 외부 의존은 `comtypes` 하나. Windows 전용.

## 설치

```powershell
python -m pip install -r tools/nvr-ui-mcp/requirements.txt   # comtypes
```

프로젝트 범위로 등록하려면 저장소 루트 `.mcp.json` 에 아래를 넣는다(또는 `claude mcp add --scope project nvr-ui -- python tools/nvr-ui-mcp/nvr_ui_mcp.py serve`). 이 저장소에서 Claude Code 를 열면 처음 한 번 승인을 묻는다. 다른 MCP 클라이언트에는 `python tools/nvr-ui-mcp/nvr_ui_mcp.py serve` 를 stdio 서버로 준다.

```json
{ "mcpServers": { "nvr-ui": { "type": "stdio", "command": "python", "args": ["tools/nvr-ui-mcp/nvr_ui_mcp.py", "serve"] } } }
```

## 도구

`target` 은 snapshot 의 ref(`e12`) · AutomationId 전체 · objectName(`ws_playback`) 중 하나. 같은 objectName 이 여럿이면 화면에 보이는 것 먼저(드라이버의 `find` 와 같다).

| 도구 | 인자 | 하는 일 | 잠금 |
|---|---|---|---|
| `launch` | `exe`? `server`? `fingerprint`? `user`? `password`? `e2e_port`?(auto) `config_dir`? `args`? `timeout_s`? | nvr-client 를 띄우고 창이 뜰 때까지 기다려 붙는다. `exe` 가 없으면 `NVR_CLIENT_EXE` → `build/{e2e,dev,check,demo}/bin/{Release,Debug}/nvr-client.exe`. Qt · FFmpeg DLL 은 `nvr-deps`(NVR_DEPS 또는 위 폴더)에서 PATH 에 넣는다. `e2e_port` auto = 드라이버 빌드면 OS 빈 포트, 0 = 끔. `config_dir` 는 `NVR_CLIENT_DATA_DIR`(기본: `%TEMP%\nvr-ui-mcp\client-*` 새 폴더). 비밀번호는 `NVR_PASSWORD` 로 넘긴다. | 잡음 |
| `attach` | `pid`? `title`? `e2e_port`? | 실행 중인 nvr-client 에 붙는다. 하나만 돌면 인자 없이. | — |
| `snapshot` | `include_offscreen`? | 프로세스의 최상위 창(주 창 · 대화 상자 · 팝업, 위에 있는 것 먼저)마다 UIA 트리를 한 줄에 요소 하나씩. | — |
| `click` | `target` | UIA Invoke → Toggle → SelectionItem → 드라이버 `click` → 실제 마우스. | 마우스일 때만 |
| `type` | `text` `target`? | 드라이버 `type`(이어 친다) → UIA Value(칸 값을 **바꾼다**) → 실제 키보드(유니코드). target 이 없으면 포커스 위젯. | 키보드일 때만 |
| `key` | `seq` `target`? | QKeySequence 글(`Return` · `Ctrl+Shift+F` · `F11` · `Ctrl+K, Ctrl+S`). 드라이버 `key` → 실제 키보드. | 키보드일 때만 |
| `select` | `target` `option`? | 목록 · 탭 항목을 UIA SelectionItem 으로 고른다. `option` 을 주면 target(콤보 상자 · 목록 · 탭 막대) 안에서 이름이 같은 항목(콤보 상자는 펼쳐서). | — |
| `drag` | `source` `to` | 드라이버 `drag` → 실제 마우스. 실제 창에서는 드라이버도 실제 마우스(SendInput)를 쓴다. | 잡음 |
| `wait_for` | `target`? `state`? `text`? `timeout_ms`?(5000) | state: `visible`(기본) · `hidden` · `enabled` · `disabled` · `checked` · `unchecked` · `selected`. `text` 는 이름 · 값에 그 글자가 보일 때까지(target 안에서). | — |
| `screenshot` | `target`? `path`? | 창 단위 `PrintWindow(PW_RENDERFULLCONTENT)` — 다른 창에 가려져도 찍히고 OpenGL 영상 타일도 나온다. target 이면 그 요소만 잘라 낸다. `{path, width, height, window}`. 기본 경로 `%TEMP%\nvr-ui-mcp\shot-*.png`. | — |
| `state` | `target` | 드라이버가 있으면 드라이버 `state`(Qt 동적 속성 `tileState` 등 포함), 없으면 UIA 값. | — |
| `close` | | `launch` 로 띄운 것은 닫고(5초 안에 안 닫히면 끝낸다), `attach` 한 것은 떼기만 한다. MCP 서버가 끝날 때도 띄운 것은 닫는다. | — |

snapshot 한 줄 형식:

```
- checkbox "재생" [ref=e12] #ws_playback [checked] @255,35,49,31
  역할      이름       ref        objectName   상태       창 기준 x,y,w,h(물리 픽셀 = screenshot PNG 픽셀)
```

상태 낱말: `disabled` · `offscreen` · `focused` · `checked` · `mixed` · `selected` · `expanded` · `collapsed` · `readonly`. 값(Value)이 있으면 `value="…"`(비밀번호 칸은 `•••`). 화면 밖 요소는 `include_offscreen` 일 때만. ref 는 펼친 순서로 붙어 같은 화면이면 다시 snapshot 해도 같다.

### 헤디드 잠금

실제 마우스 · 키보드를 쓰는 동작과 `launch` 는 `%LOCALAPPDATA%\nvr-dev\e2e.lock` 을 **공유 없이** 열어 잡는다 — PowerShell 의 `[IO.File]::Open($lock, 'OpenOrCreate', 'ReadWrite', 'None')` 과 같은 방식이라 헤디드 E2E · 데모 스크립트와 서로 막힌다(기계 전체에서 하나). 잠금은 그 동작 동안만 쥐고 놓는다. 120초 안에 얻지 못하면 그 이유로 실패한다. UIA 패턴 · 드라이버 명령만 쓰는 동작(snapshot · UIA click · screenshot …)은 잠금 없이 한다.

## 예시 흐름

MCP(에이전트): `launch {server, fingerprint, user, password}` → `snapshot` → `click {target: "ws_playback"}` → `wait_for {target: "ws_playback", state: "checked"}` → `screenshot` → (PNG 경로를 읽어 본다) → `close`.

CLI(같은 도구 · 인자는 `이름=값`, 값은 JSON 으로 읽히면 JSON): 실행마다 새 프로세스라 `launch` · `attach` 한 대상을 `%TEMP%\nvr-ui-mcp\cli-session.json` 에 적어 다음 명령이 이어 받는다.

```powershell
$t = "tools/nvr-ui-mcp/nvr_ui_mcp.py"
python $t launch server=https://127.0.0.1:17080 fingerprint=28:90:… user=admin password=…
python $t snapshot
python $t click target=ws_playback
python $t screenshot
python $t close
# 이미 떠 있는 클라이언트에: python $t attach            (여럿이면 pid=…)
```

## 시험

```powershell
python -m unittest discover -s tools/nvr-ui-mcp/tests -v          # 단위(가짜 UIA) — ctest nvr_ui_mcp_tests, check.ps1 에 들어감
python tools/nvr-ui-mcp/tests/headed_check.py build/check/bin/Release/nvr-client.exe   # 실제 창(수동)
```

- 단위 시험(`tests/test_core.py`): snapshot 직렬화 · ref 매핑 · 대상 찾기 · 동작 순서(UIA → 드라이버 → 실제 입력과 그때 잠금) · 키 이름 변환 · 드라이버 명령/왕복 · 잠금(같은 세션 겹쳐 잡기, 다른 프로세스 차단) · PNG · MCP JSON-RPC.
- 헤디드 시험(`tests/headed_check.py`): nvr-client 를 닿지 않는 서버 주소로 띄워 로그인 대화 상자에서 snapshot → click(loginUser) → type → wait_for → screenshot → close. 화면이 있는 대화형 세션에서만 돈다 — 없으면 건너뛰지 않고 그 이유로 실패한다. ctest 에는 `-DNVR_HEADED_TESTS=ON` 으로 구성할 때만 `nvr_ui_mcp_headed`(라벨 `headed`)로 들어간다(`ctest -L headed`). 헤디드 잠금을 기다린다.

## 한계

- UIA 트리는 창마다 CacheRequest 로 한 번에 받는다(요소 350개에 약 1초). `wait_for` 는 그 간격으로 다시 펼친다.
- Qt 는 탭 막대의 탭 항목에 막대와 같은 AutomationId 를 준다 — 탭은 ref 나 `select {target: "liveTabs", option: "4×4"}` 로 고른다.
- 이름 · objectName 이 없는 위젯(영상 타일 `TileWidget` · `VideoWidget` 등)은 ref 와 좌표로만 다룬다. 타일 상태(`tileState`)는 드라이버 `state` 로만 보인다.
