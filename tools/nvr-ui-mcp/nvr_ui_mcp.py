"""nvr-ui — 네이티브 nvr-client 창을 에이전트가 보고 조작하는 MCP 서버(stdio) 겸 CLI. README.md 참고.

  python tools/nvr-ui-mcp/nvr_ui_mcp.py serve                      # MCP stdio 서버(.mcp.json 이 이렇게 띄운다)
  python tools/nvr-ui-mcp/nvr_ui_mcp.py launch server=https://… user=admin password=…
  python tools/nvr-ui-mcp/nvr_ui_mcp.py snapshot
  python tools/nvr-ui-mcp/nvr_ui_mcp.py click target=ws_playback

MCP 는 표준 라이브러리로 직접 말한다(줄 단위 JSON-RPC 2.0) — Python MCP SDK 는 1.x → 2.x 에서 API 가 바뀌어(FastMCP →
MCPServer) 판에 따라 깨지므로 의존하지 않는다. 외부 의존은 UIA 를 부르는 comtypes 하나.
"""
from __future__ import annotations

import json
import os
import signal
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nvr_ui_core as core  # noqa: E402

SERVER_INFO = {"name": "nvr-ui", "version": "0.1.0"}
PROTOCOLS = ("2025-06-18", "2025-03-26", "2024-11-05")

_T = {"type": "string", "description": "ref(snapshot 의 e12) · AutomationId · objectName(예: ws_playback)"}
TOOLS = [
    ("launch", "nvr-client 를 띄우고 붙는다(헤디드 잠금 안에서). 시험 드라이버가 든 빌드면 드라이버도 켠다.", {
        "exe": {"type": "string", "description": "nvr-client.exe 경로(없으면 NVR_CLIENT_EXE → build/e2e · dev · check · demo)"},
        "server": {"type": "string", "description": "서버 REST 주소(예: https://127.0.0.1:17080)"},
        "fingerprint": {"type": "string", "description": "서버 인증서 SHA-256 지문(--fingerprint)"},
        "user": {"type": "string"},
        "password": {"type": "string", "description": "NVR_PASSWORD 로 넘긴다(서버 · 사용자 · 비밀번호가 다 있으면 바로 로그인)"},
        "e2e_port": {"type": ["integer", "string"], "description": "시험 드라이버 포트. auto(기본) = 드라이버 빌드면 빈 포트, 0 = 끔"},
        "config_dir": {"type": "string", "description": "클라이언트 설정 · 캐시 폴더(NVR_CLIENT_DATA_DIR, 기본: 새 임시 폴더)"},
        "args": {"type": "array", "items": {"type": "string"}, "description": "더 줄 인자(예: [\"--overlay\"])"},
        "timeout_s": {"type": "number", "description": "창이 뜰 때까지 기다릴 초(기본 60)"},
    }, []),
    ("attach", "실행 중인 nvr-client 창에 붙는다. 하나만 돌고 있으면 인자 없이.", {
        "pid": {"type": "integer"},
        "title": {"type": "string", "description": "창 제목에 든 글자"},
        "e2e_port": {"type": "integer", "description": "그 클라이언트가 켠 시험 드라이버 포트(있으면)"},
    }, []),
    ("snapshot", "UIA 트리를 한 줄에 요소 하나씩: 역할 \"이름\" [ref] #objectName [상태] value @x,y,w,h(창 기준 물리 픽셀). "
                 "ref 는 다음 snapshot 까지 click 등에 쓴다.", {
        "include_offscreen": {"type": "boolean", "description": "화면 밖(offscreen) 요소도"},
    }, []),
    ("click", "누른다: UIA Invoke · Toggle · SelectionItem → 시험 드라이버 click → 실제 마우스(잠금) 차례.", {"target": _T}, ["target"]),
    ("type", "글자를 친다: 드라이버 type(이어 침) → UIA Value(값을 바꿈) → 실제 키보드(잠금). target 이 없으면 포커스 위젯.",
     {"text": {"type": "string"}, "target": _T}, ["text"]),
    ("key", "키를 누른다(QKeySequence 글: Return · Ctrl+Shift+F · F11): 드라이버 key → 실제 키보드(잠금).",
     {"seq": {"type": "string"}, "target": _T}, ["seq"]),
    ("select", "항목을 고른다(UIA SelectionItem). option 을 주면 target(콤보 상자 · 목록 · 탭 막대) 안의 그 이름 항목.",
     {"target": _T, "option": {"type": "string"}}, ["target"]),
    ("drag", "source 가운데에서 끌어 to 가운데에 놓는다: 드라이버 drag → 실제 마우스. 둘 다 잠금 안에서.",
     {"source": _T, "to": _T}, ["source", "to"]),
    ("wait_for", "요소 · 상태 · 글자를 기다린다. state: visible(기본) · hidden · enabled · disabled · checked · unchecked · selected.", {
        "target": _T, "state": {"type": "string"}, "text": {"type": "string", "description": "이 글자가 이름 · 값에 보일 때까지(target 안에서)"},
        "timeout_ms": {"type": "integer", "description": "기본 5000"},
    }, []),
    ("screenshot", "창 단위 캡처(PrintWindow — 가려져도 찍힌다). target 을 주면 그 요소만. PNG 경로와 크기를 돌려준다.",
     {"target": _T, "path": {"type": "string", "description": "저장할 PNG(기본: %TEMP%\\nvr-ui-mcp\\shot-*.png)"}}, []),
    ("state", "요소 상태: 드라이버가 있으면 드라이버 state(Qt 속성 · tileState 포함), 없으면 UIA 값.", {"target": _T}, ["target"]),
    ("close", "launch 로 띄운 클라이언트는 닫고(안 닫히면 끝낸다), attach 로 붙은 것은 떼기만 한다.", {}, []),
]


class Tools:
    """도구 구현. MCP 서버와 CLI 가 같이 쓴다. make_backend · lock 은 시험에서 갈아 끼운다."""

    def __init__(self, make_backend=None, lock: core.HeadedLock | None = None, make_guard=None):
        self._make_backend = make_backend
        self._backend = None
        self.lock = lock or core.HeadedLock()
        self._make_guard = make_guard  # (since) -> IdleGuard. 시험은 가짜 시계로 갈아 끼운다
        self.session: core.Session | None = None
        self.proc = None  # launch 로 띄운 subprocess.Popen

    @property
    def backend(self):
        if self._backend is None:
            if self._make_backend is None:
                import nvr_ui_win
                self._make_backend = nvr_ui_win.WinBackend
            self._backend = self._make_backend()
        return self._backend

    def new_guard(self, since=None) -> core.IdleGuard:
        if self._make_guard is None:
            import nvr_ui_win as win
            return core.IdleGuard(win.idle_ms, win.tick_ms, since=since)
        return self._make_guard(since)

    def _need(self) -> core.Session:
        if self.session is None:
            raise core.UiError("붙은 클라이언트가 없다 — launch 또는 attach 먼저")
        return self.session

    # ---- 붙기
    def launch(self, exe=None, server=None, fingerprint=None, user=None, password=None, e2e_port="auto",
               config_dir=None, args=None, timeout_s=60):
        import nvr_ui_win as win
        self.close()
        exe = exe or win.find_client_exe()
        if not os.path.exists(exe):
            raise core.UiError(f"없다: {exe}")
        driver_build = win.has_driver(exe)
        if e2e_port in ("auto", None, ""):
            port = win.free_port() if driver_build else None
        else:
            port = int(e2e_port) or None
            if port and not driver_build:
                raise core.UiError("이 nvr-client 는 시험 드라이버가 없는 빌드다(--e2e-port 를 모른다) — e2e 프리셋으로 빌드하거나 e2e_port 를 뺀다")
        data_dir = config_dir or win.new_data_dir()
        guard = self.new_guard()
        guard.start()  # 2분 무입력이 아니면 띄우지 않는다(사용자 사용 중)
        with self.lock:
            proc = win.start_client(exe, server, fingerprint, user, password, port, data_dir, args)
            deadline = time.monotonic() + float(timeout_s)
            while not self.backend.top_windows(proc.pid):
                code = proc.poll()
                if code is not None:
                    hint = " — Qt · FFmpeg DLL 을 찾지 못했다(NVR_DEPS)" if code & 0xFFFFFFFF == 0xC0000135 else ""
                    raise core.UiError(f"nvr-client 가 창을 띄우기 전에 끝났다(종료 코드 {code:#x}){hint}")
                if time.monotonic() >= deadline:
                    proc.kill()
                    raise core.UiError(f"{timeout_s}초 안에 창이 뜨지 않았다")
                time.sleep(0.2)
            driver = core.connect_driver(port, 15, lambda: proc.poll() is None) if port else None
            if port and driver is None:
                proc.kill()
                raise core.UiError(f"시험 드라이버(127.0.0.1:{port})에 붙지 못했다")
        self.proc = proc
        self.session = core.Session(self.backend, proc.pid, self.lock, driver, launched=True, guard=guard)
        return {"pid": proc.pid, "exe": exe, "e2e_port": port, "driver": bool(driver), "config_dir": data_dir,
                "windows": _titles(proc.pid)}

    def attach(self, pid=None, title=None, e2e_port=None, launched=False, guard_since=None):
        """guard_since 는 CLI 가 앞 실행의 감시 기준점을 이어 받을 때만. 없으면 새로 붙는 것 — 2분 무입력이어야 붙는다."""
        import nvr_ui_win as win
        if pid is None:
            clients = win.find_clients()
            if title:
                clients = {p: t for p, t in clients.items() if any(title in x for x in t)}
            if len(clients) != 1:
                listing = "; ".join(f"pid {p}: {', '.join(t)}" for p, t in clients.items()) or "없음"
                raise core.UiError(f"붙을 nvr-client 를 하나로 정하지 못했다(pid 로 준다) — {listing}")
            pid = next(iter(clients))
        pid = int(pid)
        if not win.pid_alive(pid):
            raise core.UiError(f"pid {pid} 가 없다")
        guard = self.new_guard(guard_since)
        if guard_since is None:
            guard.start()  # 사용자가 쓰는 중인 클라이언트에 붙어 클릭 · 키를 보내지 않게
        if self.session and self.session.driver:
            self.session.driver.close()
        driver = None
        if e2e_port:
            driver = core.connect_driver(int(e2e_port), 3)
            if driver is None:
                raise core.UiError(f"시험 드라이버(127.0.0.1:{e2e_port})에 붙지 못했다")
        self.session = core.Session(self.backend, pid, self.lock, driver, launched=launched, guard=guard)
        return {"pid": pid, "driver": bool(driver), "windows": _titles(pid)}

    # ---- 나머지는 세션에 그대로
    def snapshot(self, include_offscreen=False):
        return self._need().snapshot(bool(include_offscreen))

    def click(self, target):
        return self._need().click(target)

    def type(self, text, target=None):
        return self._need().type(text, target)

    def key(self, seq, target=None):
        return self._need().key(seq, target)

    def select(self, target, option=None):
        return self._need().select(target, option)

    def drag(self, source, to):
        return self._need().drag(source, to)

    def wait_for(self, target=None, state=None, text=None, timeout_ms=5000):
        return self._need().wait_for(target, state, text, int(timeout_ms))

    def screenshot(self, target=None, path=None):
        return self._need().screenshot(target, path)

    def state(self, target):
        return self._need().state(target)

    def close(self):
        s, self.session = self.session, None
        if s is None:
            return {"closed": False}
        if s.driver:
            s.driver.close()
        if not s.launched:
            return {"closed": False, "detached": s.pid}
        for n in core.walk(self.backend, s.pid):
            if n.window is None and n.hwnd:
                self.backend.close_window(n.hwnd)
        if not _wait_exit(self.proc, s.pid, 5):
            _kill(self.proc, s.pid)
        self.proc = None
        return {"closed": True, "pid": s.pid}


def _titles(pid) -> list[str]:
    import nvr_ui_win as win
    return [t for _, p, t in win.visible_windows() if p == pid and t]


def _wait_exit(proc, pid, seconds) -> bool:
    import nvr_ui_win as win
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if (proc.poll() is not None) if proc else not win.pid_alive(pid):
            return True
        time.sleep(0.2)
    return False


def _kill(proc, pid):
    try:
        proc.kill() if proc else os.kill(pid, signal.SIGTERM)  # Windows 에서 SIGTERM = TerminateProcess
    except OSError:
        pass


def call(tools: Tools, name: str, arguments: dict):
    if name not in {t[0] for t in TOOLS}:
        raise core.UiError(f"모르는 도구: {name}")

    def guard():
        return tools.session.guard if tools.session and name != "close" else None
    try:
        if guard():
            guard().check()  # 앞 도구 뒤 사람 입력이 있었으면 이 도구를 하지 않는다
        result = getattr(tools, name)(**(arguments or {}))
        if guard():
            guard().check()
        return result
    except core.UserActive:
        if tools.session:
            tools.close()  # 사용자가 PC 를 쓰기 시작했다 — launch 로 띄운 앱은 닫고, attach 한 것은 떼기만 한다
        raise


def as_text(result) -> str:
    return result if isinstance(result, str) else json.dumps(result, ensure_ascii=False, indent=1)


# ---------------------------------------------------------------- MCP stdio
def tool_list() -> list[dict]:
    return [{"name": n, "description": d,
             "inputSchema": {"type": "object", "properties": props, "required": req}} for n, d, props, req in TOOLS]


def handle(tools: Tools, msg: dict) -> dict | None:
    """JSON-RPC 메시지 하나 → 응답(알림이면 None)."""
    mid, method, params = msg.get("id"), msg.get("method"), msg.get("params") or {}
    if mid is None:
        return None  # notifications/initialized 등
    if method == "initialize":
        want = params.get("protocolVersion")
        result = {"protocolVersion": want if want in PROTOCOLS else PROTOCOLS[0],
                  "capabilities": {"tools": {}}, "serverInfo": SERVER_INFO}
    elif method == "ping":
        result = {}
    elif method == "tools/list":
        result = {"tools": tool_list()}
    elif method == "tools/call":
        try:
            text, error = as_text(call(tools, params.get("name"), params.get("arguments"))), False
        except core.UiError as e:
            text, error = str(e), True
        except TypeError as e:  # 인자 이름 · 수가 틀림
            text, error = f"인자가 맞지 않는다: {e}", True
        except Exception as e:  # 예상 못 한 실패도 서버를 죽이지 않고 도구 오류로 돌려준다
            text, error = f"{type(e).__name__}: {e}", True
        result = {"content": [{"type": "text", "text": text}], "isError": error}
    else:
        return {"jsonrpc": "2.0", "id": mid, "error": {"code": -32601, "message": f"method not found: {method}"}}
    return {"jsonrpc": "2.0", "id": mid, "result": result}


def serve(tools: Tools, stdin=None, stdout=None):
    stdin = stdin or sys.stdin.buffer
    stdout = stdout or sys.stdout.buffer
    try:
        for raw in stdin:
            if not raw.strip():
                continue
            try:
                msg = json.loads(raw.decode("utf-8"))
            except ValueError:
                reply = {"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": "parse error"}}
            else:
                reply = handle(tools, msg)
            if reply is not None:
                stdout.write((json.dumps(reply, ensure_ascii=False) + "\n").encode("utf-8"))
                stdout.flush()
    finally:
        # 에이전트가 끝나면 띄운 클라이언트도 거둔다(남은 창 · 프로세스를 두지 않는다)
        if tools.session and tools.session.launched:
            tools.close()


# ---------------------------------------------------------------- CLI
SESSION_FILE = os.path.join(tempfile.gettempdir(), "nvr-ui-mcp", "cli-session.json")


def _parse_value(v: str):
    try:
        return json.loads(v)
    except ValueError:
        return v


def cli(argv: list[str]) -> int:
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__)
        print("도구:", ", ".join(t[0] for t in TOOLS))
        return 0
    name, kv = argv[0], {}
    for a in argv[1:]:
        if "=" not in a:
            print(f"인자는 이름=값: {a}", file=sys.stderr)
            return 2
        k, v = a.split("=", 1)
        kv[k] = _parse_value(v)
    tools = Tools()
    try:
        # CLI 는 실행마다 새 프로세스 — 앞의 launch · attach 를 파일로 이어 받는다(ref 는 같은 화면이면 같은 번호로 다시 붙는다)
        if name not in ("launch", "attach") and os.path.exists(SESSION_FILE):
            with open(SESSION_FILE, encoding="utf-8") as f:
                saved = json.load(f)
            tools.attach(saved["pid"], e2e_port=saved.get("e2e_port"), launched=saved.get("launched", False),
                         guard_since=saved.get("guard_since"))
        result = call(tools, name, kv)
        if name == "close" and os.path.exists(SESSION_FILE):
            os.remove(SESSION_FILE)
        elif tools.session:  # 다음 실행이 이어 받는다 — 감시 기준점(GetTickCount)도
            s = tools.session
            os.makedirs(os.path.dirname(SESSION_FILE), exist_ok=True)
            with open(SESSION_FILE, "w", encoding="utf-8") as f:
                json.dump({"pid": s.pid, "e2e_port": s.driver.port if s.driver else kv.get("e2e_port"),
                           "launched": s.launched, "guard_since": s.guard.since if s.guard else None}, f)
        print(as_text(result))
        return 0
    except (core.UiError, TypeError) as e:
        print(f"실패: {e}", file=sys.stderr)
        return 1
    finally:
        if tools.session and tools.session.driver:
            tools.session.driver.close()


def main() -> int:
    for s in (sys.stdout, sys.stderr):
        s.reconfigure(encoding="utf-8")
    if sys.argv[1:2] == ["serve"]:
        serve(Tools())
        return 0
    return cli(sys.argv[1:])


if __name__ == "__main__":
    sys.exit(main())
