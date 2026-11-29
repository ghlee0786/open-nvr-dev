"""nvr-ui 의 플랫폼 중립 부분 — UIA 트리 직렬화 · ref 매핑 · 대상 찾기 · 동작 순서(UIA 패턴 → 시험 드라이버 → 실제 입력)
· 헤디드 잠금 · 드라이버 명령 변환 · PNG 저장.

실제 UIA(comtypes) · Win32 입력 · 창 캡처는 nvr_ui_win.py 가 같은 이름의 메서드로 채운다(Backend). 단위 시험은 가짜 Backend 로
이 모듈만 시험한다(tests/test_core.py).
"""
from __future__ import annotations

import json
import os
import re
import socket
import struct
import time
import zlib
from dataclasses import dataclass, field

# UIA ControlType id(50000~) → 짧은 역할 이름(Playwright 의 role 처럼)
ROLES = {
    50000: "button", 50001: "calendar", 50002: "checkbox", 50003: "combobox", 50004: "edit", 50005: "hyperlink",
    50006: "image", 50007: "listitem", 50008: "list", 50009: "menu", 50010: "menubar", 50011: "menuitem",
    50012: "progressbar", 50013: "radio", 50014: "scrollbar", 50015: "slider", 50016: "spinner", 50017: "statusbar",
    50018: "tablist", 50019: "tab", 50020: "text", 50021: "toolbar", 50022: "tooltip", 50023: "tree",
    50024: "treeitem", 50025: "custom", 50026: "group", 50027: "thumb", 50028: "datagrid", 50029: "dataitem",
    50030: "document", 50031: "splitbutton", 50032: "window", 50033: "pane", 50034: "header", 50035: "headeritem",
    50036: "table", 50037: "titlebar", 50038: "separator", 50039: "semanticzoom", 50040: "appbar",
}

REF_RE = re.compile(r"^e\d+$")

# 사람 입력 감시(U-014 — 이 개발 PC 를 사용자가 쓰지 않을 때만 창을 띄우고 조작한다)
IDLE_NEED_S = 120      # 시작 전 이만큼 무입력
IDLE_SLACK_MS = 300    # GetTickCount 해상도 · 처리 시간 여유
OWN_ACT_MAX_MS = 1000  # 이보다 오래 걸린 UIA 값 넣기는 자기 입력으로 세지 않는다(리뷰 835f F1)


class UiError(Exception):
    """도구 호출이 실패한 이유(에이전트에게 그대로 보인다)."""


class UserActive(UiError):
    """사용자가 PC 를 쓰는 중 — 시작하지 않거나, 하던 것을 멈추고 띄운 앱을 닫는다."""


class IdleGuard:
    """사람 입력 감시. idle_ms() = 마지막 입력 뒤 지난 ms(GetLastInputInfo), now_ms() = 같은 시계의 지금(GetTickCount).
    start() 는 IDLE_NEED_S 무입력이 아니면 거절하고, check() 는 기준점 뒤에 입력이 있었으면 거절한다.
    도구가 보낸 입력은 own() 으로 기준점을 옮겨 사람 입력으로 세지 않는다. since 는 CLI 가 실행 사이에 이어 받는다."""

    def __init__(self, idle_ms, now_ms, need_s: int = IDLE_NEED_S, since: int | None = None):
        self.idle_ms, self.now_ms, self.need_ms, self.since = idle_ms, now_ms, need_s * 1000, since

    def start(self):
        idle = self.idle_ms()
        if idle < self.need_ms:
            raise UserActive(f"사용자 사용 중 — 마지막 입력 {idle // 1000}초 전(필요: {self.need_ms // 1000}초 무입력). 시작하지 않는다")
        self.since = self.now_ms()

    def check(self):
        if self.since is None:
            return
        if self.idle_ms() + IDLE_SLACK_MS < self.now_ms() - self.since:
            self.since = None
            raise UserActive("도중에 사람 입력이 있었다 — 멈추고 띄운 앱을 닫는다")

    def own(self):
        if self.since is not None:
            self.since = self.now_ms()


class Unsupported(Exception):
    """요소가 그 UIA 패턴을 지원하지 않는다 — 다음 방법으로 넘어간다."""


@dataclass
class Info:
    """요소 하나의 스냅숏 값. rect 는 화면 물리 픽셀 (left, top, right, bottom)."""
    role: str
    name: str = ""
    automation_id: str = ""
    class_name: str = ""
    rect: tuple = (0, 0, 0, 0)
    enabled: bool = True
    offscreen: bool = False
    focused: bool = False
    toggle: str | None = None      # "on" · "off" · "mixed"(Toggle 패턴이 있을 때)
    selected: bool | None = None   # SelectionItem 패턴이 있을 때
    expanded: bool | None = None   # ExpandCollapse 패턴이 있을 때
    value: str | None = None       # Value 패턴이 있을 때
    readonly: bool = False
    password: bool = False
    patterns: frozenset = frozenset()  # "invoke" · "toggle" · "select" · "value" · "expand"


@dataclass
class Node:
    ref: str
    depth: int
    info: Info
    element: object
    window: "Node | None" = None   # 이 요소가 들어 있는 최상위 창(창 자신이면 None)
    parent: "Node | None" = None
    hwnd: int = 0                  # 최상위 창일 때만


def object_name(info: Info, parent: Info | None = None) -> str:
    """AutomationId 의 끝 조각이 Qt objectName 이다(…MainWindow.appBar.ws_live → ws_live).
    이름 없는 위젯은 끝 조각이 클래스 이름(nvr::client::…) · 부모와 같은 id(탭 항목)라 objectName 이 아니다."""
    aid = info.automation_id
    if not aid or (parent is not None and parent.automation_id == aid):
        return ""
    last = aid.rsplit(".", 1)[-1]
    if "::" in last or last == info.class_name:
        return ""
    return last


def state_words(info: Info) -> list[str]:
    out = []
    if not info.enabled:
        out.append("disabled")
    if info.offscreen:
        out.append("offscreen")
    if info.focused:
        out.append("focused")
    if info.toggle == "on":
        out.append("checked")
    elif info.toggle == "mixed":
        out.append("mixed")
    if info.selected:
        out.append("selected")
    if info.expanded is True:
        out.append("expanded")
    elif info.expanded is False:
        out.append("collapsed")
    if info.readonly and "value" in info.patterns:
        out.append("readonly")
    return out


def _clip(s: str, n: int = 80) -> str:
    s = s.replace("\n", " ").replace("\r", " ")
    return s if len(s) <= n else s[: n - 1] + "…"


def format_node(node: Node) -> str:
    """한 줄: `- <역할> "<이름>" [ref=e7] #<objectName> [상태…] value="…" @x,y,w,h`.
    좌표는 최상위 창의 보이는 틀 왼쪽 위 기준(screenshot PNG 의 픽셀과 같다), 창 자신은 화면 기준."""
    i = node.info
    parts = [f"{'  ' * node.depth}- {i.role}"]
    if i.name:
        parts.append(json.dumps(_clip(i.name), ensure_ascii=False))
    parts.append(f"[ref={node.ref}]")
    on = object_name(i, node.parent.info if node.parent else None)
    if on:
        parts.append(f"#{on}")
    words = state_words(i)
    if words:
        parts.append("[" + ", ".join(words) + "]")
    if i.value and i.value != i.name:
        parts.append("value=" + json.dumps("•••" if i.password else _clip(i.value), ensure_ascii=False))
    ox, oy = (node.window.info.rect[0], node.window.info.rect[1]) if node.window else (0, 0)
    l, t, r, b = i.rect
    parts.append(f"@{l - ox},{t - oy},{r - l},{b - t}")
    return " ".join(parts)


def walk(backend, pid: int, include_offscreen: bool = False) -> list[Node]:
    """프로세스의 최상위 창(주 창 · 대화 상자 · 팝업)마다 트리를 깊이 우선으로 펼쳐 ref 를 차례로 붙인다.
    같은 화면이면 같은 순서라 ref 가 같다(CLI 가 실행마다 다시 펼쳐도 앞서 본 ref 가 맞는다)."""
    nodes: list[Node] = []

    def visit(el, depth, window, parent):
        try:
            info = backend.describe(el)
        except Exception:  # 펼치는 사이 사라진 요소
            return
        if info.offscreen and not include_offscreen and window is not None:
            return
        node = Node(f"e{len(nodes) + 1}", depth, info, el, window, parent)
        if window is None:
            node.hwnd = backend.window_handle(el)
            frame = backend.window_frame(node.hwnd) if node.hwnd else None
            if frame:
                node.info.rect = frame
        nodes.append(node)
        for child in backend.children(el):
            visit(child, depth + 1, window or node, node)

    for top in backend.top_windows(pid):
        visit(top, 0, None, None)
    return nodes


def find(nodes: list[Node], target: str) -> Node | None:
    """AutomationId 전체 · objectName(끝 조각)으로 찾는다. 여러 개면 화면에 보이는 것 먼저(드라이버의 findWidget 과 같다)."""
    hits = [n for n in nodes if n.info.automation_id == target
            or object_name(n.info, n.parent.info if n.parent else None) == target]
    if not hits:
        return None
    visible = [n for n in hits if not n.info.offscreen]
    return (visible or hits)[0]


def center(info: Info) -> tuple[int, int]:
    l, t, r, b = info.rect
    return (l + r) // 2, (t + b) // 2


# ---------------------------------------------------------------- 키 이름 → 가상 키(실제 키보드를 쓸 때)
_VK = {
    "ctrl": 0x11, "control": 0x11, "shift": 0x10, "alt": 0x12, "meta": 0x5B, "win": 0x5B,
    "return": 0x0D, "enter": 0x0D, "esc": 0x1B, "escape": 0x1B, "tab": 0x09, "backspace": 0x08,
    "delete": 0x2E, "del": 0x2E, "insert": 0x2D, "ins": 0x2D, "space": 0x20, "home": 0x24, "end": 0x23,
    "pgup": 0x21, "pageup": 0x21, "pgdown": 0x22, "pagedown": 0x22,
    "left": 0x25, "up": 0x26, "right": 0x27, "down": 0x28,
}


def parse_key_sequence(seq: str) -> list[list[int]]:
    """QKeySequence 글(드라이버 key 와 같은 형식: `Return` · `Ctrl+Shift+F` · `F11` · `Ctrl+K, Ctrl+S`) → 화음마다 VK 목록."""
    chords = []
    for chord in [c.strip() for c in seq.split(",") if c.strip()]:
        vks = []
        for k in chord.split("+"):
            name = k.strip().lower()
            if name in _VK:
                vks.append(_VK[name])
            elif re.fullmatch(r"f([1-9]|1\d|2[0-4])", name):
                vks.append(0x70 + int(name[1:]) - 1)
            elif len(name) == 1 and name.isalnum() and name.isascii():
                vks.append(ord(name.upper()))
            else:
                raise UiError(f"모르는 키: {k!r} (예: Return · Ctrl+Shift+F · F11)")
        chords.append(vks)
    if not chords:
        raise UiError("키가 비었다")
    return chords


# ---------------------------------------------------------------- 시험 드라이버(apps/nvr-client/e2e/README.md 의 명령)
def driver_command(cmd: str, **fields) -> dict:
    """드라이버 한 줄 명령. 값이 None 인 필드는 뺀다(드라이버는 없는 필드를 기본값으로 본다)."""
    out = {"cmd": cmd}
    out.update({k: v for k, v in fields.items() if v is not None})
    return out


class DriverClient:
    """127.0.0.1:<port> 줄 단위 JSON. 한 연결의 명령은 차례로 답하므로 보내고 한 줄 읽는다."""

    def __init__(self, port: int, sock=None):
        self.port = port
        self._sock = sock or socket.create_connection(("127.0.0.1", port), timeout=5)
        self._file = self._sock.makefile("rb")
        self._next = 1

    def send(self, command: dict, timeout_s: float = 20.0) -> dict:
        command = dict(command, id=self._next)
        self._next += 1
        self._sock.settimeout(timeout_s)
        self._sock.sendall((json.dumps(command, ensure_ascii=False) + "\n").encode("utf-8"))
        line = self._file.readline()
        if not line:
            raise UiError("시험 드라이버 연결이 끊겼다(클라이언트가 끝났나?)")
        reply = json.loads(line.decode("utf-8"))
        if not reply.get("ok"):
            raise UiError(f"드라이버 {command['cmd']}: {reply.get('error')}")
        reply.pop("id", None)
        reply.pop("ok", None)
        return reply

    def close(self):
        try:
            self._file.close()
            self._sock.close()
        except OSError:
            pass


def connect_driver(port: int, timeout_s: float, alive=lambda: True) -> DriverClient | None:
    deadline = time.monotonic() + timeout_s
    while True:
        try:
            return DriverClient(port)
        except OSError:
            if time.monotonic() >= deadline or not alive():
                return None
            time.sleep(0.2)


# ---------------------------------------------------------------- 헤디드 잠금(scripts/e2e.ps1 과 같은 파일)
def default_lock_path() -> str:
    base = os.environ.get("LOCALAPPDATA") or os.path.expanduser("~")
    return os.path.join(base, "nvr-dev", "e2e.lock")


def open_exclusive(path: str):
    """공유 없이(share 0) 연다 — 다른 프로세스가 이 파일을 어떤 방식으로 열고 있어도(.NET FileShare.None · 바이트 잠금) 실패하고,
    잡고 있는 동안 남은 아무도 못 연다. 그래서 e2e.ps1 이 어느 방식으로 잠그든 서로 막힌다. 못 열면 None."""
    import ctypes
    from ctypes import wintypes
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.CreateFileW.restype = wintypes.HANDLE
    k32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                                wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    os.makedirs(os.path.dirname(path), exist_ok=True)
    GENERIC_RW, OPEN_ALWAYS = 0xC0000000, 4
    h = k32.CreateFileW(path, GENERIC_RW, 0, None, OPEN_ALWAYS, 0x80, None)
    if h in (None, wintypes.HANDLE(-1).value):
        return None
    return h


def close_handle(h):
    import ctypes
    ctypes.windll.kernel32.CloseHandle(ctypes.c_void_p(h))


class HeadedLock:
    """기계 전체에서 실제 마우스 · 키보드 · 클라이언트 띄우기는 하나만. with 로 잡고 같은 세션 안에서는 겹쳐 잡아도 된다."""

    def __init__(self, path: str | None = None, timeout_s: float = 120.0, opener=open_exclusive, closer=close_handle):
        self.path = path or default_lock_path()
        self.timeout_s = timeout_s
        self._open, self._close = opener, closer
        self._handle = None
        self._depth = 0

    def __enter__(self):
        if self._depth == 0:
            deadline = time.monotonic() + self.timeout_s
            while True:
                self._handle = self._open(self.path)
                if self._handle is not None:
                    break
                if time.monotonic() >= deadline:
                    raise UiError(f"헤디드 잠금({self.path})을 {self.timeout_s:.0f}초 안에 얻지 못했다 — "
                                  "다른 헤디드 실행(scripts/e2e.ps1 · 다른 nvr-ui 세션)이 쥐고 있다")
                time.sleep(0.25)
        self._depth += 1
        return self

    def __exit__(self, *exc):
        self._depth -= 1
        if self._depth == 0:
            self._close(self._handle)
            self._handle = None
        return False

    @property
    def held(self) -> bool:
        return self._depth > 0


# ---------------------------------------------------------------- PNG(표준 라이브러리만)
def encode_png(width: int, height: int, bgra: bytes) -> bytes:
    """위에서 아래로 놓인 32비트 BGRA(GetDIBits) → RGB PNG."""
    px = width * height
    rgb = bytearray(px * 3)
    rgb[0::3] = bgra[2:px * 4:4]
    rgb[1::3] = bgra[1:px * 4:4]
    rgb[2::3] = bgra[0:px * 4:4]
    stride = width * 3
    raw = b"".join(b"\x00" + bytes(rgb[y * stride:(y + 1) * stride]) for y in range(height))

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


# ---------------------------------------------------------------- 세션: 도구 하나 = 메서드 하나
@dataclass
class Session:
    """붙은 nvr-client 하나. backend 는 UIA + Win32(nvr_ui_win.WinBackend 또는 시험용 가짜)."""
    backend: object
    pid: int
    lock: HeadedLock = field(default_factory=HeadedLock)
    driver: DriverClient | None = None
    launched: bool = False
    nodes: list = field(default_factory=list)
    refs: dict = field(default_factory=dict)
    guard: IdleGuard | None = None  # 사람 입력 감시(launch 로 띄운 것만)

    # ---- 보기
    def snapshot(self, include_offscreen: bool = False) -> str:
        self.nodes = walk(self.backend, self.pid, include_offscreen)
        self.refs = {n.ref: n for n in self.nodes}
        if not self.nodes:
            raise UiError(f"pid {self.pid} 의 창이 없다(끝났거나 아직 뜨지 않았다)")
        head = f"# pid {self.pid} · 요소 {len(self.nodes)}개 · 시험 드라이버 " + (
            f"127.0.0.1:{self.driver.port}" if self.driver else "없음(UIA 만)")
        return "\n".join([head] + [format_node(n) for n in self.nodes])

    def resolve(self, target: str) -> Node:
        """ref(e12) · AutomationId · objectName → 요소. ref 는 마지막 snapshot 기준(아직 없으면 지금 펼친다)."""
        if not target:
            raise UiError("대상(target)이 비었다")
        if REF_RE.match(target):
            if not self.refs:
                self.snapshot()
            node = self.refs.get(target)
            if node is None:
                raise UiError(f"ref {target} 가 없다 — snapshot 을 다시 본다")
            try:
                node.info = self.backend.refresh(node.element)  # snapshot 뒤 바뀐 상태 · 위치
            except Exception:
                raise UiError(f"ref {target} 의 요소가 사라졌다 — snapshot 을 다시 본다")
            return node
        node = find(walk(self.backend, self.pid), target)
        if node is None:
            raise UiError(f"찾지 못했다: {target} (ref · AutomationId · objectName)")
        return node

    def _objname(self, node: Node) -> str:
        return object_name(node.info, node.parent.info if node.parent else None)

    def _top_window(self, node: Node | None = None) -> Node:
        if node is not None:
            return node.window or node
        tops = [n for n in walk(self.backend, self.pid) if n.window is None]
        if not tops:
            raise UiError(f"pid {self.pid} 의 창이 없다")
        return tops[0]  # 최상위 창은 z 순서(위에서부터)로 온다 — 열린 대화 상자가 먼저

    def _own_input(self, send):
        """실제 마우스 · 키보드 입력. 보내기 직전에 사람 입력이 없었는지 보고, 보낸 뒤 기준점을 옮긴다(자기 입력은 세지 않음)."""
        if self.guard:
            self.guard.check()
        result = send()
        if self.guard:
            self.guard.own()
        return result

    def _act(self, element, pattern, *args):
        """UIA 조작(값 넣기 · 누르기 · 고르기 · 펼치기 · 포커스). 직전에 사람 입력을 본다.
        Qt 는 UIA 값 넣기를 키 입력으로 넣어 마지막 입력 시각이 바뀐다(U-014 진단 — value 만 그랬다) — 그래서 짧게(OWN_ACT_MAX_MS)
        끝난 value · invoke 만 자기 입력으로 세고(own), 나머지와 오래 걸린 조작(확인 대화 등)은 뒤에서 다시 본다 — 그 사이 사람 입력을 지우지 않게."""
        g = self.guard
        if g:
            g.check()
        t0 = g.now_ms() if g else 0
        result = self.backend.act(element, pattern, *args)
        if g:
            # Invoke 도 그렇다(U-060 실측: 무입력 637초 → S1-06 분리 Invoke 직후 0.14초)
            if pattern in ("value", "invoke") and g.now_ms() - t0 <= OWN_ACT_MAX_MS:
                g.own()
            else:
                g.check()
        return result

    def _mouse(self, node: Node, action: str, to: Node | None = None):
        with self.lock:
            self._own_input(lambda: self.backend.foreground(self._top_window(node).hwnd))  # 앞으로 가져오기의 Alt 도 자기 입력(U-041)
            if action == "drag":
                self._own_input(lambda: self.backend.mouse_drag(center(node.info), center(to.info)))
            else:
                self._own_input(lambda: self.backend.mouse_click(*center(node.info)))

    # ---- 조작
    def click(self, target: str) -> dict:
        node = self.resolve(target)
        i = node.info
        if not i.enabled:
            raise UiError(f"꺼져 있다: {target}")
        for pattern in ("invoke", "toggle", "select"):
            if pattern in i.patterns:
                try:
                    self._act(node.element, pattern)
                    return {"method": f"uia:{pattern}", "ref": node.ref}
                except Unsupported:
                    pass
        name = self._objname(node)
        if self.driver and name:
            self.driver.send(driver_command("click", objectName=name))
            return {"method": "driver:click", "ref": node.ref}
        self._mouse(node, "click")
        return {"method": "mouse", "ref": node.ref}

    def type(self, text: str, target: str | None = None) -> dict:
        node = self.resolve(target) if target else None
        name = self._objname(node) if node else ""
        if self.driver and (name or not target):
            self.driver.send(driver_command("type", objectName=name or None, text=text))
            return {"method": "driver:type"}
        # UIA Value 는 칸의 글을 통째로 바꾼다(드라이버 type 은 이어 친다 — 빈 칸에 칠 때는 같다)
        if node and "value" in node.info.patterns and not node.info.readonly:
            try:
                self._act(node.element, "value", text)
                return {"method": "uia:value", "ref": node.ref}
            except Unsupported:
                pass
        with self.lock:
            self._own_input(lambda: self.backend.foreground(self._top_window(node).hwnd))  # 앞으로 가져오기의 Alt 도 자기 입력(U-041)
            if node:
                self._act(node.element, "focus")
            self._own_input(lambda: self.backend.type_text(text))
        return {"method": "keyboard"}

    def key(self, seq: str, target: str | None = None) -> dict:
        node = self.resolve(target) if target else None
        name = self._objname(node) if node else ""
        if self.driver and (name or not target):
            self.driver.send(driver_command("key", objectName=name or None, seq=seq))
            return {"method": "driver:key"}
        chords = parse_key_sequence(seq)
        with self.lock:
            self._own_input(lambda: self.backend.foreground(self._top_window(node).hwnd))  # 앞으로 가져오기의 Alt 도 자기 입력(U-041)
            if node:
                self._act(node.element, "focus")
            for vks in chords:
                self._own_input(lambda vks=vks: self.backend.press_keys(vks))
        return {"method": "keyboard"}

    def select(self, target: str, option: str | None = None) -> dict:
        """목록 · 탭 항목 하나를 고른다. option 을 주면 target(콤보 상자 · 목록 · 탭 막대) 안에서 이름이 option 인 항목을."""
        node = self.resolve(target)
        if option is None:
            item = node
        else:
            if "expand" in node.info.patterns:
                try:
                    self._act(node.element, "expand")
                except Unsupported:
                    pass
            nodes = walk(self.backend, self.pid)
            # 콤보 상자의 목록은 따로 뜬 팝업 창에 있을 수 있다 — target 아래부터, 없으면 프로세스 전체에서
            inside = [n for n in nodes if n.info.name == option and _under(n, node)]
            anywhere = [n for n in nodes if n.info.name == option and "select" in n.info.patterns]
            item = (inside or anywhere or [None])[0]
            if item is None:
                raise UiError(f"{target} 에 {option!r} 항목이 없다")
        for pattern in ("select", "invoke"):
            if pattern in item.info.patterns:
                try:
                    self._act(item.element, pattern)
                    return {"method": f"uia:{pattern}", "ref": item.ref}
                except Unsupported:
                    pass
        raise UiError(f"고를 수 없는 요소다(SelectionItem · Invoke 패턴 없음): {item.ref}")

    def drag(self, source: str, to: str) -> dict:
        a, b = self.resolve(source), self.resolve(to)
        na, nb = self._objname(a), self._objname(b)
        if self.driver and na and nb:
            # 실제 창에서는 드라이버도 실제 마우스(SendInput)로 끈다 — 잠금을 잡는다
            with self.lock:
                reply = self.driver.send(driver_command("drag", **{"from": na, "to": nb}))
            return {"method": "driver:drag", "native": reply.get("native")}
        self._mouse(a, "drag", b)
        return {"method": "mouse"}

    def wait_for(self, target: str | None = None, state: str | None = None, text: str | None = None,
                 timeout_ms: int = 5000) -> dict:
        """target 이 (state 대로) 될 때까지 · text 글자가 (target 안에) 보일 때까지 기다린다.
        state: visible(기본) · hidden · enabled · disabled · checked · unchecked · selected."""
        if not target and not text:
            raise UiError("target 또는 text 가 있어야 한다")
        if state and state not in _STATES:
            raise UiError(f"state 는 {', '.join(_STATES)} 중 하나")
        started = time.monotonic()
        last = ""
        while True:
            nodes = walk(self.backend, self.pid)
            node = None
            if target:
                node = find(nodes, target) if not REF_RE.match(target) else self._ref_now(target, nodes)
            ok, last = _check(node, nodes, target, state, text)
            if ok:
                out = {"elapsed_ms": int((time.monotonic() - started) * 1000)}
                if node is not None:
                    out["element"] = format_node(node).strip()
                return out
            if (time.monotonic() - started) * 1000 >= timeout_ms:
                raise UiError(f"시간 초과({timeout_ms}ms): {last}")
            time.sleep(0.1)

    def _ref_now(self, ref: str, nodes: list[Node]) -> Node | None:
        old = self.refs.get(ref)
        if old is None:
            raise UiError(f"ref {ref} 가 없다 — snapshot 을 다시 본다")
        # 같은 요소를 지금 트리에서 다시 찾는다(AutomationId · 역할 · 이름이 같은 것)
        for n in nodes:
            if (n.info.automation_id, n.info.role, n.info.name) == (old.info.automation_id, old.info.role, old.info.name):
                return n
        return None

    def screenshot(self, target: str | None = None, path: str | None = None) -> dict:
        """창 단위 PrintWindow — 다른 창에 가려져도 찍힌다. target 을 주면 그 요소만 잘라 낸다."""
        node = self.resolve(target) if target else None
        top = self._top_window(node)
        crop = None
        if node is not None and node is not top:
            l, t, r, b = node.info.rect
            ox, oy = top.info.rect[0], top.info.rect[1]
            crop = (l - ox, t - oy, r - ox, b - oy)
        if not path:
            import tempfile
            d = os.path.join(tempfile.gettempdir(), "nvr-ui-mcp")
            os.makedirs(d, exist_ok=True)
            path = os.path.join(d, f"shot-{time.strftime('%Y%m%d-%H%M%S')}-{int(time.time() * 1000) % 1000:03d}.png")
        path = os.path.abspath(path)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        w, h = self.backend.capture(top.hwnd, path, crop)
        return {"path": path, "width": w, "height": h, "window": top.info.name}

    def state(self, target: str) -> dict:
        node = self.resolve(target)
        name = self._objname(node)
        if self.driver and name:
            return dict(self.driver.send(driver_command("state", objectName=name)), source="driver")
        i = node.info
        ox, oy = (node.window.info.rect[0], node.window.info.rect[1]) if node.window else (0, 0)
        return {"source": "uia", "ref": node.ref, "role": i.role, "name": i.name, "automationId": i.automation_id,
                "objectName": name, "class": i.class_name, "visible": not i.offscreen, "enabled": i.enabled,
                "checked": None if i.toggle is None else i.toggle == "on", "selected": i.selected,
                "value": None if i.password else i.value,
                "geometry": [i.rect[0] - ox, i.rect[1] - oy, i.rect[2] - i.rect[0], i.rect[3] - i.rect[1]]}


_STATES = ("visible", "hidden", "enabled", "disabled", "checked", "unchecked", "selected")


def _under(node: Node, ancestor: Node) -> bool:
    p = node.parent
    while p is not None:
        if p.info.automation_id == ancestor.info.automation_id and p.info.role == ancestor.info.role:
            return True
        p = p.parent
    return False


def _check(node, nodes, target, state, text):
    if target and state == "hidden":
        return (node is None or node.info.offscreen), f"{target} 가 아직 보인다"
    if target and node is None:
        return False, f"{target} 가 없다"
    if target:
        i = node.info
        want = {None: not i.offscreen, "visible": not i.offscreen, "enabled": i.enabled, "disabled": not i.enabled,
                "checked": i.toggle == "on", "unchecked": i.toggle == "off", "selected": bool(i.selected)}[state]
        if not want:
            return False, f"{target}: {state or 'visible'} 아님 — {format_node(node).strip()}"
    if text:
        scope = [n for n in nodes if node is None or n is node or _under(n, node)]
        if not any(text in (n.info.name or "") or text in (n.info.value or "") for n in scope):
            return False, f"글자 {text!r} 가 보이지 않는다"
    return True, ""
