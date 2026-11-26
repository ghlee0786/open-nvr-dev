"""nvr-ui 의 Windows 부분 — UIA(comtypes) · Win32 입력(SendInput) · 창 캡처(PrintWindow) · nvr-client 띄우기 · 찾기.
nvr_ui_core.Session 이 쓰는 Backend 메서드를 채운다."""
from __future__ import annotations

import ctypes
import glob
import os
import socket
import subprocess
import tempfile
import time
from ctypes import wintypes

import nvr_ui_core as core

user32 = ctypes.WinDLL("user32", use_last_error=True)
gdi32 = ctypes.WinDLL("gdi32")
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
dwmapi = ctypes.WinDLL("dwmapi")

# 물리 픽셀로 보고 받는다 — UIA 사각형 · GetWindowRect · PrintWindow · SendInput 좌표가 모두 같은 단위가 된다(배율 125% 화면 등).
try:
    user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # PER_MONITOR_AWARE_V2
except (AttributeError, OSError):
    pass

for _f, _args, _res in [
    ("IsWindowVisible", [wintypes.HWND], wintypes.BOOL),
    ("IsIconic", [wintypes.HWND], wintypes.BOOL),
    ("GetWindowRect", [wintypes.HWND, ctypes.POINTER(wintypes.RECT)], wintypes.BOOL),
    ("GetWindowThreadProcessId", [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)], wintypes.DWORD),
    ("GetWindowTextW", [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int], ctypes.c_int),
    ("GetWindowDC", [wintypes.HWND], wintypes.HDC),
    ("ReleaseDC", [wintypes.HWND, wintypes.HDC], ctypes.c_int),
    ("PrintWindow", [wintypes.HWND, wintypes.HDC, wintypes.UINT], wintypes.BOOL),
    ("SetForegroundWindow", [wintypes.HWND], wintypes.BOOL),
    ("ShowWindow", [wintypes.HWND, ctypes.c_int], wintypes.BOOL),
    ("SetCursorPos", [ctypes.c_int, ctypes.c_int], wintypes.BOOL),
    ("PostMessageW", [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM], wintypes.BOOL),
    ("OpenInputDesktop", [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD], wintypes.HANDLE),
    ("CloseDesktop", [wintypes.HANDLE], wintypes.BOOL),
]:
    getattr(user32, _f).argtypes, getattr(user32, _f).restype = _args, _res
kernel32.OpenProcess.argtypes, kernel32.OpenProcess.restype = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD], wintypes.HANDLE
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
kernel32.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR,
                                                ctypes.POINTER(wintypes.DWORD)]
kernel32.SetErrorMode.argtypes = [wintypes.UINT]
dwmapi.DwmGetWindowAttribute.argtypes = [wintypes.HWND, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD]
gdi32.CreateCompatibleDC.argtypes, gdi32.CreateCompatibleDC.restype = [wintypes.HDC], wintypes.HDC
gdi32.CreateCompatibleBitmap.argtypes, gdi32.CreateCompatibleBitmap.restype = [wintypes.HDC, ctypes.c_int, ctypes.c_int], wintypes.HBITMAP
gdi32.SelectObject.argtypes, gdi32.SelectObject.restype = [wintypes.HDC, wintypes.HGDIOBJ], wintypes.HGDIOBJ
gdi32.DeleteObject.argtypes = [wintypes.HGDIOBJ]
gdi32.DeleteDC.argtypes = [wintypes.HDC]
gdi32.GetDIBits.argtypes = [wintypes.HDC, wintypes.HBITMAP, wintypes.UINT, wintypes.UINT, ctypes.c_void_p,
                            ctypes.c_void_p, wintypes.UINT]

_EnumProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
user32.EnumWindows.argtypes = [_EnumProc, wintypes.LPARAM]


def interactive_desktop() -> str | None:
    """실제 화면 · 입력이 있는 세션인가. 아니면 그 이유(헤디드 시험이 SKIP 이 아니라 이 이유로 실패한다)."""
    h = user32.OpenInputDesktop(0, False, 0x0001)  # DESKTOP_READOBJECTS
    if not h:
        return (f"입력 데스크톱을 열지 못했다(오류 {ctypes.get_last_error()}) — 서비스 · 세션 0 · 잠긴 화면처럼 "
                "화면이 없는 세션이다. 로그인한 사용자의 데스크톱에서 돌린다")
    user32.CloseDesktop(h)
    return None


# ---------------------------------------------------------------- 창 · 프로세스
def _window_text(hwnd) -> str:
    buf = ctypes.create_unicode_buffer(512)
    user32.GetWindowTextW(hwnd, buf, 512)
    return buf.value


def _window_pid(hwnd) -> int:
    pid = wintypes.DWORD()
    user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
    return pid.value


def visible_windows() -> list[tuple[int, int, str]]:
    """(hwnd, pid, 제목) — z 순서(위에서부터)."""
    out = []

    def cb(hwnd, _):
        if user32.IsWindowVisible(hwnd):
            out.append((hwnd, _window_pid(hwnd), _window_text(hwnd)))
        return True

    user32.EnumWindows(_EnumProc(cb), 0)
    return out


def process_image(pid: int) -> str:
    h = kernel32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not h:
        return ""
    try:
        buf = ctypes.create_unicode_buffer(1024)
        n = wintypes.DWORD(1024)
        kernel32.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(n))
        return buf.value
    finally:
        kernel32.CloseHandle(h)


def find_clients() -> dict[int, list[str]]:
    """실행 중인 nvr-client 프로세스 → 보이는 창 제목들."""
    out: dict[int, list[str]] = {}
    for hwnd, pid, title in visible_windows():
        if title and os.path.basename(process_image(pid)).lower() == "nvr-client.exe":
            out.setdefault(pid, []).append(title)
    return out


def pid_alive(pid: int) -> bool:
    h = kernel32.OpenProcess(0x1000, False, pid)
    if not h:
        return False
    code = wintypes.DWORD()
    kernel32.GetExitCodeProcess(h, ctypes.byref(code))
    kernel32.CloseHandle(h)
    return code.value == 259  # STILL_ACTIVE


# ---------------------------------------------------------------- 띄우기
REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


def find_client_exe() -> str:
    """NVR_CLIENT_EXE → 저장소 build/<e2e|dev|check|demo>/bin/<Release|Debug>/nvr-client.exe(드라이버가 든 e2e 먼저)."""
    if os.environ.get("NVR_CLIENT_EXE"):
        return os.environ["NVR_CLIENT_EXE"]
    for b in ("e2e", "dev", "check", "demo"):
        for cfg in ("Release", "Debug"):
            p = os.path.join(REPO, "build", b, "bin", cfg, "nvr-client.exe")
            if os.path.exists(p):
                return p
    raise core.UiError("nvr-client.exe 를 찾지 못했다 — exe 인자나 NVR_CLIENT_EXE 로 준다(빌드: cmake --preset e2e)")


def find_deps() -> str | None:
    """scripts/check.ps1 의 Find-Deps 와 같은 규칙: NVR_DEPS → 위 폴더로 올라가며 nvr-deps."""
    if os.environ.get("NVR_DEPS") and os.path.isdir(os.environ["NVR_DEPS"]):
        return os.environ["NVR_DEPS"]
    d = REPO
    for _ in range(6):
        d = os.path.dirname(d)
        if os.path.isdir(os.path.join(d, "nvr-deps")):
            return os.path.join(d, "nvr-deps")
    return None


def dll_dirs() -> list[str]:
    deps = find_deps()
    if not deps:
        return []
    out = [os.path.join(deps, "ffmpeg", "bin")]
    qts = sorted(glob.glob(os.path.join(deps, "Qt", "6.*", "msvc2022_64", "bin")))
    return out + qts[-1:]


def has_driver(exe: str) -> bool:
    """e2e 프리셋(NVR_E2E_DRIVER=ON) 빌드인가 — 일반 빌드는 --e2e-port 를 모르는 인자로 보고 끝나 버리므로 넣기 전에 본다.
    --help 는 GUI 앱이라 메시지 창이 뜨므로 쓰지 않고, 실행 파일에 든 옵션 이름(QStringLiteral = UTF-16)을 찾는다."""
    with open(exe, "rb") as f:
        return "e2e-port".encode("utf-16-le") in f.read()


def free_port() -> int:
    # 포트 슬롯 헬퍼가 main 에 없다(2026-10-25) — scripts/e2e.ps1 의 Get-FreePort 처럼 포트 0 으로 OS 에 받는다
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def start_client(exe: str, server: str | None, fingerprint: str | None, user: str | None, password: str | None,
                 e2e_port: int | None, data_dir: str, extra_args: list[str] | None = None) -> subprocess.Popen:
    args = [exe]
    if server:
        args += ["--server", server]
    if fingerprint:
        args += ["--fingerprint", fingerprint]
    if user:
        args += ["--user", user]
    if e2e_port:
        args += ["--e2e-port", str(e2e_port)]
    args += extra_args or []
    env = dict(os.environ)
    env["PATH"] = os.pathsep.join(dll_dirs() + [env.get("PATH", "")])
    env["NVR_CLIENT_DATA_DIR"] = data_dir
    # check.ps1 · ctest 는 offscreen 으로 돌린다 — 그 환경을 물려받으면 창이 화면에 뜨지 않는다
    env.pop("QT_QPA_PLATFORM", None)
    if password:
        env["NVR_PASSWORD"] = password
    else:
        env.pop("NVR_PASSWORD", None)
    # DLL 이 없을 때 시스템 오류 창(누군가 닫아야 함) 대신 곧바로 끝나게 — 자식이 오류 모드를 물려받는다
    kernel32.SetErrorMode(0x0001 | 0x0002)  # SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX
    return subprocess.Popen(args, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL, creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)


def new_data_dir() -> str:
    """설정 폴더를 주지 않으면 매번 새 임시 폴더 — 사용자의 %LOCALAPPDATA%\\OpenNVR 와 섞지 않는다."""
    return tempfile.mkdtemp(prefix="client-", dir=_tmp_root())


def _tmp_root() -> str:
    d = os.path.join(tempfile.gettempdir(), "nvr-ui-mcp")
    os.makedirs(d, exist_ok=True)
    return d


# ---------------------------------------------------------------- 입력
class _MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD),
                ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD), ("dwExtraInfo", ctypes.c_size_t)]


class _KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wintypes.WORD), ("wScan", wintypes.WORD), ("dwFlags", wintypes.DWORD),
                ("time", wintypes.DWORD), ("dwExtraInfo", ctypes.c_size_t)]


class _INPUTUNION(ctypes.Union):
    _fields_ = [("mi", _MOUSEINPUT), ("ki", _KEYBDINPUT), ("pad", ctypes.c_byte * 32)]


class _INPUT(ctypes.Structure):
    _fields_ = [("type", wintypes.DWORD), ("u", _INPUTUNION)]


def _send(*inputs):
    arr = (_INPUT * len(inputs))(*inputs)
    if user32.SendInput(len(inputs), arr, ctypes.sizeof(_INPUT)) != len(inputs):
        raise core.UiError(f"SendInput 실패(오류 {ctypes.get_last_error()}) — 잠긴 화면 · 권한이 높은 창일 수 있다")


def _mouse(flags):
    i = _INPUT(type=0)
    i.u.mi = _MOUSEINPUT(0, 0, 0, flags, 0, 0)
    return i


def _key(vk=0, scan=0, flags=0):
    i = _INPUT(type=1)
    i.u.ki = _KEYBDINPUT(vk, scan, flags, 0, 0)
    return i


_LEFTDOWN, _LEFTUP, _KEYUP, _UNICODE = 0x0002, 0x0004, 0x0002, 0x0004


# ---------------------------------------------------------------- 사람 입력 감시(U-014)
class _LASTINPUTINFO(ctypes.Structure):
    _fields_ = [("cbSize", wintypes.UINT), ("dwTime", wintypes.DWORD)]


kernel32.GetTickCount.restype = wintypes.DWORD


def tick_ms() -> int:
    """부팅 뒤 ms(GetTickCount — GetLastInputInfo 와 같은 시계, 프로세스 사이에도 같다)."""
    return int(kernel32.GetTickCount())


def idle_ms() -> int:
    """이 세션의 마지막 키보드 · 마우스 입력 뒤 지난 ms."""
    li = _LASTINPUTINFO(cbSize=ctypes.sizeof(_LASTINPUTINFO))
    if not user32.GetLastInputInfo(ctypes.byref(li)):
        raise core.UiError(f"GetLastInputInfo 실패(오류 {ctypes.get_last_error()})")
    return (int(kernel32.GetTickCount()) - li.dwTime) & 0xFFFFFFFF


# ---------------------------------------------------------------- UIA
class WinBackend:
    def __init__(self):
        import comtypes
        import comtypes.client
        comtypes.CoInitialize()
        comtypes.client.GetModule("UIAutomationCore.dll")
        from comtypes.gen import UIAutomationClient as U
        self.U = U
        self.uia = comtypes.client.CreateObject(U.CUIAutomation, interface=U.IUIAutomation)
        self._pattern_ids = {
            "invoke": (U.UIA_InvokePatternId, U.IUIAutomationInvokePattern, U.UIA_IsInvokePatternAvailablePropertyId),
            "toggle": (U.UIA_TogglePatternId, U.IUIAutomationTogglePattern, U.UIA_IsTogglePatternAvailablePropertyId),
            "select": (U.UIA_SelectionItemPatternId, U.IUIAutomationSelectionItemPattern,
                       U.UIA_IsSelectionItemPatternAvailablePropertyId),
            "value": (U.UIA_ValuePatternId, U.IUIAutomationValuePattern, U.UIA_IsValuePatternAvailablePropertyId),
            "expand": (U.UIA_ExpandCollapsePatternId, U.IUIAutomationExpandCollapsePattern,
                       U.UIA_IsExpandCollapsePatternAvailablePropertyId),
        }

        # 요소마다 속성을 하나씩 물으면 프로세스 사이 왕복이 수천 번이다(349개에 5초) — 창마다 하위 트리 전체를
        # 속성과 함께 한 번에 받아 둔다(CacheRequest). describe · children 은 그 캐시를 읽고, 조작 직전에는 refresh 로 다시 읽는다.
        self._props = [U.UIA_ControlTypePropertyId, U.UIA_NamePropertyId, U.UIA_AutomationIdPropertyId,
                       U.UIA_ClassNamePropertyId, U.UIA_BoundingRectanglePropertyId, U.UIA_IsEnabledPropertyId,
                       U.UIA_IsOffscreenPropertyId, U.UIA_HasKeyboardFocusPropertyId, U.UIA_IsPasswordPropertyId,
                       U.UIA_NativeWindowHandlePropertyId, U.UIA_ToggleToggleStatePropertyId,
                       U.UIA_SelectionItemIsSelectedPropertyId, U.UIA_ExpandCollapseExpandCollapseStatePropertyId,
                       U.UIA_ValueValuePropertyId, U.UIA_ValueIsReadOnlyPropertyId] + [
                           avail for _, _, avail in self._pattern_ids.values()]
        self._subtree = self._cache_request(U.TreeScope_Subtree)
        self._element = self._cache_request(U.TreeScope_Element)

    def _cache_request(self, scope):
        cr = self.uia.CreateCacheRequest()
        for p in self._props:
            cr.AddProperty(p)
        cr.TreeScope = scope
        cr.TreeFilter = self.uia.ControlViewCondition
        return cr

    # ---- 트리
    def top_windows(self, pid: int) -> list:
        order = {hwnd: i for i, (hwnd, p, _) in enumerate(visible_windows()) if p == pid}
        cond = self.uia.CreatePropertyCondition(self.U.UIA_ProcessIdPropertyId, pid)
        found = self.uia.GetRootElement().FindAllBuildCache(self.U.TreeScope_Children, cond, self._subtree)
        els = [found.GetElement(i) for i in range(found.Length)]
        return sorted(els, key=lambda e: order.get(self.window_handle(e), 1 << 30))

    def children(self, el) -> list:
        try:
            arr = el.GetCachedChildren()
        except Exception:  # 펼치는 사이 사라진 요소
            return []
        return [arr.GetElement(i) for i in range(arr.Length)] if arr else []

    def _prop(self, el, pid):
        return el.GetCachedPropertyValue(pid)

    def refresh(self, el) -> core.Info:
        return self.describe(el.BuildUpdatedCache(self._element))

    def describe(self, el) -> core.Info:
        U = self.U
        r = el.CachedBoundingRectangle
        patterns = frozenset(k for k, (_, _, avail) in self._pattern_ids.items() if self._prop(el, avail) is True)
        info = core.Info(
            role=core.ROLES.get(el.CachedControlType, str(el.CachedControlType)),
            name=el.CachedName or "", automation_id=el.CachedAutomationId or "",
            class_name=el.CachedClassName or "", rect=(r.left, r.top, r.right, r.bottom),
            enabled=bool(el.CachedIsEnabled), offscreen=bool(el.CachedIsOffscreen),
            focused=bool(el.CachedHasKeyboardFocus), password=bool(el.CachedIsPassword), patterns=patterns)
        if "toggle" in patterns:
            info.toggle = {0: "off", 1: "on", 2: "mixed"}.get(self._prop(el, U.UIA_ToggleToggleStatePropertyId))
        if "select" in patterns:
            info.selected = bool(self._prop(el, U.UIA_SelectionItemIsSelectedPropertyId))
        if "expand" in patterns:
            st = self._prop(el, U.UIA_ExpandCollapseExpandCollapseStatePropertyId)
            info.expanded = None if st == 3 else st in (1, 2)  # 3 = LeafNode
        if "value" in patterns:
            v = self._prop(el, U.UIA_ValueValuePropertyId)
            info.value = v if isinstance(v, str) else None
            info.readonly = bool(self._prop(el, U.UIA_ValueIsReadOnlyPropertyId))
        return info

    def window_handle(self, el) -> int:
        try:
            return int(el.CachedNativeWindowHandle or 0)
        except Exception:
            return 0

    def window_frame(self, hwnd) -> tuple | None:
        """보이는 창 틀(DWM 확장 틀 — GetWindowRect 는 보이지 않는 크기 조절 테두리까지 넣는다)."""
        r = wintypes.RECT()
        if dwmapi.DwmGetWindowAttribute(wintypes.HWND(hwnd), 9, ctypes.byref(r), ctypes.sizeof(r)) != 0:
            if not user32.GetWindowRect(hwnd, ctypes.byref(r)):
                return None
        return (r.left, r.top, r.right, r.bottom)

    # ---- UIA 패턴(마우스 · 키보드 없이)
    def act(self, el, pattern: str, *args):
        if pattern == "focus":
            el.SetFocus()
            return
        pid, iface, _ = self._pattern_ids[pattern]
        try:
            p = el.GetCurrentPattern(pid)
            if not p:
                raise core.Unsupported(pattern)
            p = p.QueryInterface(iface)
            if pattern == "invoke":
                p.Invoke()
            elif pattern == "toggle":
                p.Toggle()
            elif pattern == "select":
                p.Select()
            elif pattern == "value":
                p.SetValue(args[0])
            elif pattern == "expand":
                p.Expand()
        except core.Unsupported:
            raise
        except Exception as e:  # 패턴은 있다는데 거절(COMError) — 다음 방법으로
            raise core.Unsupported(f"{pattern}: {e}")

    # ---- 실제 입력(잠금 안에서만 부른다)
    def foreground(self, hwnd):
        if not hwnd:
            return
        if user32.IsIconic(hwnd):
            user32.ShowWindow(hwnd, 9)  # SW_RESTORE
        # 다른 프로세스가 앞에 있으면 SetForegroundWindow 가 거절된다 — Alt 를 한 번 눌렀다 떼면 허용된다(알려진 우회)
        _send(_key(0x12), _key(0x12, flags=_KEYUP))
        user32.SetForegroundWindow(hwnd)
        time.sleep(0.15)

    def mouse_click(self, x, y):
        user32.SetCursorPos(x, y)
        time.sleep(0.05)
        _send(_mouse(_LEFTDOWN), _mouse(_LEFTUP))
        time.sleep(0.1)

    def mouse_drag(self, a, b):
        user32.SetCursorPos(*a)
        _send(_mouse(_LEFTDOWN))
        steps = 12
        for i in range(1, steps + 1):
            time.sleep(0.03)
            user32.SetCursorPos(a[0] + (b[0] - a[0]) * i // steps, a[1] + (b[1] - a[1]) * i // steps)
        time.sleep(0.1)
        _send(_mouse(_LEFTUP))
        time.sleep(0.1)

    def type_text(self, text: str):
        # KEYEVENTF_UNICODE 로 UTF-16 단위마다 — 한글 · 기호도 자판 배치와 관계없이 들어간다
        for unit in _utf16_units(text):
            _send(_key(scan=unit, flags=_UNICODE), _key(scan=unit, flags=_UNICODE | _KEYUP))
        time.sleep(0.05)

    def press_keys(self, vks: list[int]):
        _send(*[_key(v) for v in vks], *[_key(v, flags=_KEYUP) for v in reversed(vks)])
        time.sleep(0.05)

    # ---- 캡처
    def capture(self, hwnd, path: str, crop: tuple | None = None) -> tuple[int, int]:
        if not hwnd:
            raise core.UiError("창 핸들이 없다")
        if user32.IsIconic(hwnd):
            user32.ShowWindow(hwnd, 4)  # SW_SHOWNOACTIVATE — 최소화된 창은 PrintWindow 가 그리지 못한다
            time.sleep(0.3)
        wr = wintypes.RECT()
        user32.GetWindowRect(hwnd, ctypes.byref(wr))
        w, h = wr.right - wr.left, wr.bottom - wr.top
        wdc = user32.GetWindowDC(hwnd)
        mdc = gdi32.CreateCompatibleDC(wdc)
        bmp = gdi32.CreateCompatibleBitmap(wdc, w, h)
        old = gdi32.SelectObject(mdc, bmp)
        try:
            # PW_RENDERFULLCONTENT(2): DirectComposition · OpenGL(QOpenGLWidget 영상 타일)까지 그린다
            if not user32.PrintWindow(hwnd, mdc, 2):
                raise core.UiError("PrintWindow 실패")

            class BMI(ctypes.Structure):
                _fields_ = [("biSize", wintypes.DWORD), ("biWidth", wintypes.LONG), ("biHeight", wintypes.LONG),
                            ("biPlanes", wintypes.WORD), ("biBitCount", wintypes.WORD),
                            ("biCompression", wintypes.DWORD), ("rest", wintypes.DWORD * 6)]

            bmi = BMI(ctypes.sizeof(BMI), w, -h, 1, 32, 0)  # 높이 음수 = 위에서 아래로
            buf = ctypes.create_string_buffer(w * h * 4)
            gdi32.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bmi), 0)
        finally:
            gdi32.SelectObject(mdc, old)
            gdi32.DeleteObject(bmp)
            gdi32.DeleteDC(mdc)
            user32.ReleaseDC(hwnd, wdc)
        # 보이는 틀 기준으로 자른다(snapshot 좌표 · crop 도 이 기준)
        fl, ft, fr, fb = self.window_frame(hwnd) or (wr.left, wr.top, wr.right, wr.bottom)
        box = (fl - wr.left, ft - wr.top, fr - wr.left, fb - wr.top)
        if crop:
            box = (box[0] + crop[0], box[1] + crop[1], box[0] + crop[2], box[1] + crop[3])
        x0, y0 = max(0, box[0]), max(0, box[1])
        x1, y1 = min(w, box[2]), min(h, box[3])
        if x1 <= x0 or y1 <= y0:
            raise core.UiError("찍을 영역이 비었다(요소가 창 밖에 있다)")
        raw = buf.raw
        cw, ch = x1 - x0, y1 - y0
        rows = b"".join(raw[(y * w + x0) * 4:(y * w + x1) * 4] for y in range(y0, y1))
        with open(path, "wb") as f:
            f.write(core.encode_png(cw, ch, rows))
        return cw, ch

    def close_window(self, hwnd):
        user32.PostMessageW(hwnd, 0x0010, 0, 0)  # WM_CLOSE


def _utf16_units(text: str):
    data = text.encode("utf-16-le")
    return [int.from_bytes(data[i:i + 2], "little") for i in range(0, len(data), 2)]
