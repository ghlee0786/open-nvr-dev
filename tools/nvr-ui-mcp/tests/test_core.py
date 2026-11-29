"""nvr_ui_core 단위 시험 — 가짜 UIA 트리 · 가짜 드라이버로 직렬화 · ref 매핑 · 동작 순서 · 잠금 · 명령 변환을 본다(창 없음)."""
import io
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import unittest
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import nvr_ui_core as core  # noqa: E402
import nvr_ui_mcp  # noqa: E402

PREFIX = "QApplication.nvr::client::ui::MainWindow"


class El:
    def __init__(self, info, kids=(), hwnd=0, reject=()):
        self.info, self.kids, self.hwnd, self.reject = info, list(kids), hwnd, set(reject)


class FakeBackend:
    """WinBackend 와 같은 메서드. 실제 입력은 기록만 하고, 그때 잠금을 쥐고 있었는지도 남긴다."""

    def __init__(self, windows, lock=None):
        self.windows, self.lock, self.log = windows, lock, []
        self.on_walk = None

    def top_windows(self, pid):
        if self.on_walk:
            self.on_walk()
        return self.windows.get(pid, [])

    def describe(self, el):
        return core.Info(**vars(el.info))

    refresh = describe

    def children(self, el):
        return el.kids

    def window_handle(self, el):
        return el.hwnd

    def window_frame(self, hwnd):
        return None

    def act(self, el, pattern, *args):
        if pattern in el.reject:
            raise core.Unsupported(pattern)
        self.log.append(("act", el.info.name, pattern) + args)

    def _input(self, *what):
        self.log.append(what + (("locked",) if self.lock and self.lock.held else ("UNLOCKED",)))

    def foreground(self, hwnd):
        self._input("foreground", hwnd)

    def mouse_click(self, x, y):
        self._input("click", x, y)

    def mouse_drag(self, a, b):
        self._input("drag", a, b)

    def type_text(self, text):
        self._input("type", text)

    def press_keys(self, vks):
        self._input("keys", tuple(vks))

    def capture(self, hwnd, path, crop):
        self.log.append(("capture", hwnd, crop))
        return (crop[2] - crop[0], crop[3] - crop[1]) if crop else (800, 600)


class FakeDriver:
    port = 17190

    def __init__(self):
        self.sent = []

    def send(self, cmd, timeout_s=20.0):
        self.sent.append(cmd)
        return {"native": True} if cmd["cmd"] == "drag" else {"objectName": cmd.get("objectName")}

    def close(self):
        pass


class NullLock(core.HeadedLock):
    def __init__(self):
        super().__init__("unused", opener=lambda p: 1, closer=lambda h: None)


def info(role, name="", aid="", cls="", rect=(0, 0, 10, 10), **kw):
    return core.Info(role=role, name=name, automation_id=aid, class_name=cls, rect=rect, **kw)


def main_window():
    """주 창: 앱 막대(라이브 · 재생) · 꺼진 단추 · 비밀번호 칸 · 탭 막대(항목은 막대와 같은 id) · 이름 없는 위젯 · 화면 밖 요소."""
    bar = PREFIX + ".appBar"
    tabs = PREFIX + ".liveTabs"
    return El(info("window", "Open NVR — admin", "", "nvr::client::ui::MainWindow", (100, 50, 900, 650)), [
        El(info("group", "", bar, "nvr::client::ui::AppBar", (101, 81, 899, 121)), [
            El(info("checkbox", "라이브", bar + ".ws_live", "QToolButton", (190, 85, 250, 115), toggle="on",
                    patterns=frozenset({"toggle"}))),
            El(info("checkbox", "재생", bar + ".ws_playback", "QToolButton", (260, 85, 300, 115), toggle="off",
                    patterns=frozenset({"toggle"}))),
            El(info("button", "꺼짐", bar + ".off", "QToolButton", enabled=False, patterns=frozenset({"invoke"}))),
        ]),
        El(info("edit", "비밀번호", PREFIX + ".loginPassword", "QLineEdit", (110, 130, 310, 160), value="secret",
                password=True, patterns=frozenset({"value"}))),
        El(info("edit", "메모", PREFIX + ".memo", "QLineEdit", (110, 170, 310, 200), value="",
                patterns=frozenset({"value"}))),
        El(info("tablist", "2×2", tabs, "QTabBar", (110, 210, 400, 240)), [
            El(info("tab", "2×2", tabs, "", (110, 210, 200, 240), selected=True, patterns=frozenset({"select"}))),
            El(info("tab", "4×4", tabs, "", (200, 210, 290, 240), selected=False, patterns=frozenset({"select"}))),
        ]),
        El(info("group", "", PREFIX + ".nvr::client::gridview::GridView", "nvr::client::gridview::GridView",
                (110, 250, 890, 640)), [
            El(info("text", "타일", PREFIX + ".grid.label", "QLabel", (120, 260, 200, 280))),
        ]),
        El(info("group", "숨은", PREFIX + ".hiddenPage", "QWidget", offscreen=True), [
            El(info("button", "숨은 단추", PREFIX + ".hiddenPage.ws_playback", "QToolButton", offscreen=True,
                    patterns=frozenset({"invoke"}))),
        ]),
    ], hwnd=0x1234)


def session(driver=None, windows=None):
    lock = NullLock()
    backend = FakeBackend(windows or {7: [main_window()]}, lock)
    return core.Session(backend, 7, lock, driver), backend


class SnapshotTest(unittest.TestCase):
    def test_format(self):
        s, _ = session()
        text = s.snapshot()
        self.assertEqual(text.splitlines(), [
            "# pid 7 · 요소 12개 · 시험 드라이버 없음(UIA 만)",
            '- window "Open NVR — admin" [ref=e1] @100,50,800,600',
            "  - group [ref=e2] #appBar @1,31,798,40",
            '    - checkbox "라이브" [ref=e3] #ws_live [checked] @90,35,60,30',
            '    - checkbox "재생" [ref=e4] #ws_playback @160,35,40,30',
            '    - button "꺼짐" [ref=e5] #off [disabled] @-100,-50,10,10',
            '  - edit "비밀번호" [ref=e6] #loginPassword value="•••" @10,80,200,30',
            '  - edit "메모" [ref=e7] #memo @10,120,200,30',
            '  - tablist "2×2" [ref=e8] #liveTabs @10,160,290,30',
            '    - tab "2×2" [ref=e9] [selected] @10,160,90,30',
            '    - tab "4×4" [ref=e10] @100,160,90,30',
            "  - group [ref=e11] @10,200,780,390",
            '    - text "타일" [ref=e12] #label @20,210,80,20',
        ])

    def test_offscreen_included_on_request(self):
        s, _ = session()
        text = s.snapshot(include_offscreen=True)
        self.assertIn('- group "숨은" [ref=e13] #hiddenPage [offscreen]', text)
        self.assertIn('- button "숨은 단추" [ref=e14] #ws_playback [offscreen]', text)

    def test_no_window(self):
        s, _ = session(windows={7: []})
        with self.assertRaisesRegex(core.UiError, "창이 없다"):
            s.snapshot()

    def test_object_name_rules(self):
        self.assertEqual(core.object_name(info("x", aid="A.b.ws_live", cls="QToolButton")), "ws_live")
        self.assertEqual(core.object_name(info("x", aid="A.nvr::client::X", cls="nvr::client::X")), "")
        self.assertEqual(core.object_name(info("x", aid="A.QScrollBar", cls="QScrollBar")), "")
        self.assertEqual(core.object_name(info("x", aid="A.t"), info("y", aid="A.t")), "")  # 부모와 같은 id
        self.assertEqual(core.object_name(info("x")), "")


class RefTest(unittest.TestCase):
    def test_refs_stable_across_snapshots(self):
        s, _ = session()
        first = s.snapshot()
        self.assertEqual(first, s.snapshot())
        self.assertEqual(s.resolve("e4").info.name, "재생")

    def test_ref_without_snapshot_walks_first(self):
        s, _ = session()
        self.assertEqual(s.resolve("e3").info.name, "라이브")

    def test_resolve_by_object_name_and_automation_id(self):
        s, _ = session()
        self.assertEqual(s.resolve("ws_playback").info.name, "재생")  # 화면 밖 같은 이름보다 보이는 것
        self.assertEqual(s.resolve(PREFIX + ".appBar.ws_live").info.name, "라이브")
        with self.assertRaisesRegex(core.UiError, "찾지 못했다"):
            s.resolve("nope")

    def test_unknown_and_stale_ref(self):
        s, b = session()
        s.snapshot()
        with self.assertRaisesRegex(core.UiError, "e99 가 없다"):
            s.resolve("e99")
        b.refresh = lambda el: (_ for _ in ()).throw(RuntimeError("gone"))
        with self.assertRaisesRegex(core.UiError, "사라졌다"):
            s.resolve("e3")


class ActionTest(unittest.TestCase):
    def test_click_prefers_uia_pattern_without_lock(self):
        s, b = session(FakeDriver())
        self.assertEqual(s.click("ws_playback")["method"], "uia:toggle")
        self.assertEqual(b.log, [("act", "재생", "toggle")])
        self.assertEqual(s.driver.sent, [])

    def test_click_falls_back_to_driver_then_mouse(self):
        s, b = session(FakeDriver())
        s.resolve("ws_playback").element.reject.add("toggle")
        self.assertEqual(s.click("ws_playback")["method"], "driver:click")
        self.assertEqual(s.driver.sent, [{"cmd": "click", "objectName": "ws_playback"}])

        s, b = session()
        s.resolve("ws_playback").element.reject.add("toggle")
        self.assertEqual(s.click("ws_playback")["method"], "mouse")
        self.assertEqual(b.log, [("foreground", 0x1234, "locked"), ("click", 280, 100, "locked")])

    def test_click_unnamed_element_uses_mouse_even_with_driver(self):
        s, b = session(FakeDriver())
        self.assertEqual(s.click("e11")["method"], "mouse")  # objectName 이 없어 드라이버가 찾을 수 없다
        self.assertEqual(s.driver.sent, [])

    def test_click_disabled(self):
        s, _ = session()
        with self.assertRaisesRegex(core.UiError, "꺼져 있다"):
            s.click("off")

    def test_type(self):
        s, _ = session(FakeDriver())
        self.assertEqual(s.type("한글 abc", "memo")["method"], "driver:type")
        s.type("x")
        self.assertEqual(s.driver.sent, [{"cmd": "type", "objectName": "memo", "text": "한글 abc"},
                                         {"cmd": "type", "text": "x"}])
        s, b = session()
        self.assertEqual(s.type("hello", "memo")["method"], "uia:value")
        self.assertEqual(b.log, [("act", "메모", "value", "hello")])
        b.log.clear()
        self.assertEqual(s.type("hi", "e12")["method"], "keyboard")  # Value 패턴 없음 → 실제 키보드
        self.assertEqual(b.log, [("foreground", 0x1234, "locked"), ("act", "타일", "focus"), ("type", "hi", "locked")])

    def test_key(self):
        s, _ = session(FakeDriver())
        s.key("Ctrl+Shift+F")
        self.assertEqual(s.driver.sent, [{"cmd": "key", "seq": "Ctrl+Shift+F"}])
        s, b = session()
        s.key("Return", "memo")
        self.assertEqual(b.log[-1], ("keys", (0x0D,), "locked"))

    def test_select(self):
        s, b = session()
        self.assertEqual(s.select("liveTabs", "4×4")["method"], "uia:select")
        self.assertEqual(b.log, [("act", "4×4", "select")])
        with self.assertRaisesRegex(core.UiError, "항목이 없다"):
            s.select("liveTabs", "9×9")
        with self.assertRaisesRegex(core.UiError, "고를 수 없는"):
            s.select("memo")

    def test_drag(self):
        s, b = session(FakeDriver())
        self.assertEqual(s.drag("ws_live", "memo"), {"method": "driver:drag", "native": True})
        self.assertEqual(s.driver.sent, [{"cmd": "drag", "from": "ws_live", "to": "memo"}])
        s, b = session()
        s.drag("ws_live", "memo")
        self.assertEqual(b.log[-1], ("drag", (220, 100), (210, 185), "locked"))

    def test_drag_via_driver_holds_lock(self):
        held = []
        s, _ = session(FakeDriver())
        s.driver.send = lambda cmd, timeout_s=20.0: held.append(s.lock.held) or {}
        s.drag("ws_live", "memo")
        self.assertEqual(held, [True])  # 실제 창에서는 드라이버도 실제 마우스로 끈다

    def test_state(self):
        s, _ = session(FakeDriver())
        self.assertEqual(s.state("ws_live"), {"objectName": "ws_live", "source": "driver"})
        s, _ = session()
        st = s.state("loginPassword")
        self.assertEqual((st["source"], st["value"], st["geometry"]), ("uia", None, [10, 80, 200, 30]))

    def test_screenshot_crops_element(self):
        s, b = session()
        with tempfile.TemporaryDirectory() as d:
            r = s.screenshot("ws_live", os.path.join(d, "a.png"))
        self.assertEqual((r["width"], r["height"]), (60, 30))
        self.assertEqual(b.log, [("capture", 0x1234, (90, 35, 150, 65))])

    def test_wait_for(self):
        s, b = session()
        calls = []

        def flip():
            calls.append(1)
            if len(calls) == 3:  # 세 번째 펼침에서 재생이 켜진다
                b.windows[7][0].kids[0].kids[1].info.toggle = "on"
        b.on_walk = flip
        r = s.wait_for("ws_playback", "checked", timeout_ms=3000)
        self.assertIn("[checked]", r["element"])
        self.assertEqual(len(calls), 3)
        self.assertIn("elapsed_ms", s.wait_for(text="타일"))
        s.wait_for("ws_nothing", "hidden")
        with self.assertRaisesRegex(core.UiError, r"시간 초과\(200ms\)"):
            s.wait_for("ws_live", "disabled", timeout_ms=200)
        with self.assertRaisesRegex(core.UiError, "state 는"):
            s.wait_for("ws_live", "blue")


class KeyTest(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(core.parse_key_sequence("Return"), [[0x0D]])
        self.assertEqual(core.parse_key_sequence("Ctrl+Shift+F"), [[0x11, 0x10, ord("F")]])
        self.assertEqual(core.parse_key_sequence("F11"), [[0x7A]])
        self.assertEqual(core.parse_key_sequence("Ctrl+K, Ctrl+S"), [[0x11, ord("K")], [0x11, ord("S")]])
        with self.assertRaisesRegex(core.UiError, "모르는 키"):
            core.parse_key_sequence("Ctrl+Banana")


class LockTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.dir.name, "nvr-dev", "e2e.lock")

    def tearDown(self):
        self.dir.cleanup()

    def test_default_path(self):
        self.assertTrue(core.default_lock_path().endswith(os.path.join("nvr-dev", "e2e.lock")))

    def test_exclusive_reentrant_and_released(self):
        a = core.HeadedLock(self.path, timeout_s=0.3)
        b = core.HeadedLock(self.path, timeout_s=0.3)
        with a:
            with a:  # 같은 세션에서 겹쳐 잡기
                self.assertTrue(a.held)
            self.assertTrue(a.held)
            with self.assertRaisesRegex(core.UiError, "잠금"):
                with b:
                    pass
        self.assertFalse(a.held)
        with b:
            self.assertTrue(b.held)

    def test_blocks_other_process(self):
        """다른 프로세스가 여는 것도 막는다(e2e.ps1 이 .NET 으로 열 때와 같은 OS 수준 공유 거부)."""
        probe = ("import sys; sys.path.insert(0, sys.argv[1]); import nvr_ui_core as c; "
                 "h = c.open_exclusive(sys.argv[2]); print('none' if h is None else 'got')")
        tool_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")

        def other():
            return subprocess.run([sys.executable, "-c", probe, tool_dir, self.path], capture_output=True,
                                  text=True, check=True).stdout.strip()
        with core.HeadedLock(self.path):
            self.assertEqual(other(), "none")
        self.assertEqual(other(), "got")


class DriverTest(unittest.TestCase):
    def test_command(self):
        self.assertEqual(core.driver_command("type", objectName=None, text="a"), {"cmd": "type", "text": "a"})

    def test_client_round_trip(self):
        srv = socket.socket()
        srv.bind(("127.0.0.1", 0))
        srv.listen(1)
        got = []

        def serve():
            conn, _ = srv.accept()
            f = conn.makefile("rb")
            for line in f:
                cmd = json.loads(line)
                got.append(cmd)
                reply = {"id": cmd["id"], "ok": cmd["cmd"] != "bad"}
                reply.update({"error": "찾지 못했다: x"} if cmd["cmd"] == "bad" else {"visible": True})
                conn.sendall((json.dumps(reply, ensure_ascii=False) + "\n").encode())
            conn.close()
        t = threading.Thread(target=serve, daemon=True)
        t.start()
        d = core.connect_driver(srv.getsockname()[1], 2)
        self.assertEqual(d.send({"cmd": "state", "objectName": "a"}), {"visible": True})
        with self.assertRaisesRegex(core.UiError, "찾지 못했다: x"):
            d.send({"cmd": "bad"})
        d.close()
        t.join(2)
        srv.close()
        self.assertEqual([c["id"] for c in got], [1, 2])

    def test_connect_gives_up(self):
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        self.assertIsNone(core.connect_driver(port, 0.3))


class PngTest(unittest.TestCase):
    def test_encode(self):
        bgra = bytes([0, 0, 255, 255, 0, 255, 0, 255, 255, 0, 0, 255, 1, 2, 3, 255])  # 빨강 초록 / 파랑 (3,2,1)
        png = core.encode_png(2, 2, bgra)
        self.assertEqual(png[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(png[16:24], (2).to_bytes(4, "big") + (2).to_bytes(4, "big"))
        idat_len = int.from_bytes(png[33:37], "big")
        raw = zlib.decompress(png[41:41 + idat_len])
        self.assertEqual(raw, b"\x00" + bytes([255, 0, 0, 0, 255, 0]) + b"\x00" + bytes([0, 0, 255, 3, 2, 1]))


class McpTest(unittest.TestCase):
    def rpc(self, tools, *msgs):
        out = io.BytesIO()
        nvr_ui_mcp.serve(tools, io.BytesIO(b"".join(json.dumps(m).encode() + b"\n" for m in msgs)), out)
        return [json.loads(x) for x in out.getvalue().splitlines()]

    def test_protocol(self):
        tools = nvr_ui_mcp.Tools(make_backend=lambda: FakeBackend({}), lock=NullLock())
        r = self.rpc(tools,
                     {"jsonrpc": "2.0", "id": 1, "method": "initialize",
                      "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "t"}}},
                     {"jsonrpc": "2.0", "method": "notifications/initialized"},
                     {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
                     {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "snapshot", "arguments": {}}},
                     {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "click", "arguments": {"bogus": 1}}},
                     {"jsonrpc": "2.0", "id": 5, "method": "nope"})
        self.assertEqual([m["id"] for m in r], [1, 2, 3, 4, 5])
        self.assertEqual(r[0]["result"]["protocolVersion"], "2025-06-18")
        self.assertEqual(r[0]["result"]["capabilities"], {"tools": {}})
        names = [t["name"] for t in r[1]["result"]["tools"]]
        self.assertEqual(names, ["launch", "attach", "snapshot", "click", "type", "key", "select", "drag", "wait_for",
                                 "screenshot", "state", "close"])
        self.assertTrue(all(t["inputSchema"]["type"] == "object" for t in r[1]["result"]["tools"]))
        self.assertTrue(r[2]["result"]["isError"])
        self.assertIn("launch 또는 attach 먼저", r[2]["result"]["content"][0]["text"])
        self.assertIn("인자가 맞지 않는다", r[3]["result"]["content"][0]["text"])
        self.assertEqual(r[4]["error"]["code"], -32601)

    def test_tool_call_through_session(self):
        tools = nvr_ui_mcp.Tools(make_backend=lambda: FakeBackend({}), lock=NullLock())
        tools.session, backend = session()
        r = self.rpc(tools, {"jsonrpc": "2.0", "id": 1, "method": "tools/call",
                             "params": {"name": "click", "arguments": {"target": "ws_playback"}}})
        self.assertFalse(r[0]["result"]["isError"])
        self.assertEqual(json.loads(r[0]["result"]["content"][0]["text"])["method"], "uia:toggle")


class FakeClock:
    """GetTickCount · GetLastInputInfo 대신. input() 은 사람(또는 도구)의 입력 시각을 지금으로."""
    def __init__(self, now=1_000_000, last_input=0):
        self.now, self.last = now, last_input

    def idle_ms(self):
        return self.now - self.last

    def tick_ms(self):
        return self.now

    def input(self):
        self.last = self.now

    def guard(self, since=None):
        return core.IdleGuard(self.idle_ms, self.tick_ms, since=since)


class IdleGuardTest(unittest.TestCase):
    def test_start_needs_two_minutes_without_input(self):
        c = FakeClock(now=1_000_000, last_input=1_000_000 - 119_000)
        with self.assertRaisesRegex(core.UserActive, "사용자 사용 중 — 마지막 입력 119초 전"):
            c.guard().start()
        c.now += 1_000
        g = c.guard()
        g.start()
        self.assertEqual(g.since, c.now)

    def test_human_input_after_start_is_caught(self):
        c = FakeClock(last_input=0)
        g = c.guard()
        g.start()
        c.now += 5_000
        g.check()  # 입력 없음
        c.input()  # 사람이 마우스를 움직였다
        c.now += 1_000
        with self.assertRaisesRegex(core.UserActive, "도중에 사람 입력"):
            g.check()
        g.check()  # 한 번 알린 뒤에는 꺼진다(띄운 앱은 이미 닫는다)

    def test_own_input_is_not_counted(self):
        c = FakeClock(last_input=0)
        s, backend = session()
        s.guard = c.guard()
        s.guard.start()
        c.now += 3_000
        backend_click = backend.mouse_click

        def click_as_input(x, y):
            backend_click(x, y)
            c.input()  # SendInput 은 마지막 입력 시각을 바꾼다
        backend.mouse_click = click_as_input
        self.assertEqual(s.click("e11")["method"], "mouse")
        c.now += 2_000
        s.guard.check()  # 도구 자신의 클릭은 사람 입력이 아니다

    def test_foreground_alt_is_own_input(self):
        """U-041 진단: 창을 앞으로 가져올 때 보내는 Alt 도 SendInput 이라 마지막 입력 시각을 바꾼다 — 자기 입력으로 세야 한다."""
        c = FakeClock(last_input=0)
        s, backend = session()
        s.guard = c.guard()
        s.guard.start()
        c.now += 3_000
        fg = backend.foreground

        def foreground_as_input(hwnd):
            fg(hwnd)
            c.now += 150
            c.input()  # foreground 의 Alt 누름 · 뗌
            c.now += 150
        backend.foreground = foreground_as_input
        self.assertEqual(s.key("Enter", "memo")["method"], "keyboard")
        c.now += 2_000
        s.guard.check()

    def test_human_input_before_foreground_still_caught(self):
        c = FakeClock(last_input=0)
        s, backend = session()
        s.guard = c.guard()
        s.guard.start()
        c.now += 3_000
        c.input()
        c.now += 1_000
        with self.assertRaises(core.UserActive):
            s.key("Enter", "memo")
        self.assertFalse([e for e in backend.log if e[0] in ("foreground", "keys")], "사람 입력 뒤에는 창도 앞으로 가져오지 않는다")

    def test_human_input_blocks_next_real_input(self):
        c = FakeClock(last_input=0)
        s, backend = session()
        s.guard = c.guard()
        s.guard.start()
        c.now += 3_000
        c.input()
        c.now += 1_000
        with self.assertRaises(core.UserActive):
            s.click("e11")
        self.assertFalse([e for e in backend.log if e[0] == "click"], "사람 입력 뒤에는 클릭을 보내지 않는다")

    def test_tool_call_closes_launched_app_on_human_input(self):
        c = FakeClock(last_input=0)
        tools = nvr_ui_mcp.Tools(make_backend=lambda: FakeBackend({}), lock=NullLock(), make_guard=c.guard)
        tools.session, _ = session()
        tools.session.launched = True
        tools.session.guard = c.guard()
        tools.session.guard.start()
        closed = []
        tools.close = lambda: closed.append(True) or {"closed": True}
        c.now += 10_000
        nvr_ui_mcp.call(tools, "snapshot", {})
        self.assertEqual(closed, [])
        c.input()
        c.now += 500
        with self.assertRaises(core.UserActive):
            nvr_ui_mcp.call(tools, "snapshot", {})
        self.assertEqual(closed, [True], "사람 입력이 있으면 띄운 앱을 닫는다")

    def test_launch_refuses_while_user_active(self):
        c = FakeClock(now=1_000_000, last_input=1_000_000 - 30_000)
        tools = nvr_ui_mcp.Tools(make_backend=lambda: FakeBackend({}), lock=NullLock(), make_guard=c.guard)
        exe = os.path.abspath(__file__)  # 있는 파일이면 된다 — 띄우기 전에 거절해야 한다
        import nvr_ui_win
        started = []
        orig = nvr_ui_win.start_client, nvr_ui_win.has_driver
        nvr_ui_win.start_client = lambda *a, **k: started.append(a)
        nvr_ui_win.has_driver = lambda exe: False
        try:
            with self.assertRaisesRegex(core.UserActive, "사용자 사용 중"):
                tools.launch(exe=exe, config_dir=tempfile.gettempdir())
        finally:
            nvr_ui_win.start_client, nvr_ui_win.has_driver = orig
        self.assertEqual(started, [], "사용자 사용 중이면 클라이언트를 띄우지 않는다")


class UiaInputGuardTest(unittest.TestCase):
    """U-014 진단: Qt 는 UIA 값 넣기를 키 입력으로 바꿔 마지막 입력 시각을 바꾼다 — 도구 자신의 입력으로 세야 한다."""
    def test_uia_value_is_own_input(self):
        c = FakeClock(last_input=0)
        s, backend = session()
        s.guard = c.guard()
        s.guard.start()
        c.now += 3_000
        act = backend.act

        def act_as_input(el, pattern, *args):
            r = act(el, pattern, *args)
            c.input()  # UIA SetValue 가 키 입력으로 들어가 GetLastInputInfo 가 바뀐다
            return r
        backend.act = act_as_input
        self.assertEqual(s.type("hi", "memo")["method"], "uia:value")
        c.now += 2_000
        s.guard.check()  # 도구 자신의 UIA 조작은 사람 입력이 아니다

    def test_uia_invoke_is_own_input(self):
        # U-060 측정(19:42): 무입력 637초에서 S1-06(분리) UIA Invoke 직후 GetLastInputInfo 가 0.14초 — Invoke 도 입력 시각을 바꾼다
        c = FakeClock(last_input=0)
        s, backend = session()
        s.guard = c.guard()
        s.guard.start()
        c.now += 3_000
        act = backend.act

        def act_as_input(el, pattern, *args):
            r = act(el, pattern, *args)
            c.now += 140
            c.input()
            return r
        backend.act = act_as_input
        node = s.resolve("e3")  # 감시는 패턴 이름으로만 가른다 — 실측 S1-06 은 invoke · value 단추
        s._act(node.element, "invoke")
        c.now += 2_000
        s.guard.check()  # 짧게 끝난 도구 자신의 Invoke 는 사람 입력이 아니다

    def test_human_input_blocks_uia_action(self):
        c = FakeClock(last_input=0)
        s, backend = session()
        s.guard = c.guard()
        s.guard.start()
        c.now += 3_000
        c.input()
        c.now += 1_000
        with self.assertRaises(core.UserActive):
            s.type("hi", "memo")
        self.assertFalse([e for e in backend.log if e[0] == "act"], "사람 입력 뒤에는 UIA 조작도 하지 않는다")


class SlowActGuardTest(unittest.TestCase):
    """리뷰 835f F1: 오래 걸린 UIA 조작(확인 대화가 뜬 Invoke 등) 동안의 사람 입력을 own() 으로 지우지 않는다."""
    def slow_session(self, ms):
        c = FakeClock(last_input=0)
        s, backend = session()
        s.guard = c.guard()
        s.guard.start()
        c.now += 3_000
        act = backend.act

        def slow_act(el, pattern, *args):
            r = act(el, pattern, *args)
            c.now += ms // 2
            c.input()  # 그 사이 사람이 마우스를 움직였다
            c.now += ms - ms // 2
            return r
        backend.act = slow_act
        return s, c

    def test_slow_value_with_human_input_is_caught(self):
        s, _ = self.slow_session(5_000)
        with self.assertRaises(core.UserActive):
            s.type("hi", "memo")

    def test_slow_invoke_with_human_input_is_caught(self):
        s, _ = self.slow_session(5_000)
        with self.assertRaises(core.UserActive):
            s.click("ws_playback")  # toggle 패턴 — value 가 아니면 짧아도 자기 입력으로 세지 않는다

    def test_slow_real_invoke_with_human_input_is_caught(self):
        # 18e5 MINOR: 위 시험은 toggle 단추라 invoke 를 안 잰다 — 1초 넘게 걸린 invoke 는 own 하지 않고 뒤에서 잡는다
        s, _ = self.slow_session(5_000)
        node = s.resolve("e3")
        with self.assertRaises(core.UserActive):
            s._act(node.element, "invoke")

    def test_quick_non_value_input_is_not_forgiven(self):
        s, _ = self.slow_session(200)
        with self.assertRaises(core.UserActive):
            s.click("ws_playback")


class AttachGuardTest(unittest.TestCase):
    """리뷰 F1: attach 로 붙는 길도 사람 입력 감시를 지나야 한다(도중 입력이면 앱은 닫지 않고 떼기만)."""
    def setUp(self):
        import nvr_ui_win
        self.win = nvr_ui_win
        self.saved = nvr_ui_win.find_clients, nvr_ui_win.pid_alive
        nvr_ui_win.find_clients = lambda: {7: ["Open NVR — admin"]}
        nvr_ui_win.pid_alive = lambda pid: True
        self.backend = FakeBackend({7: [main_window()]}, NullLock())

    def tearDown(self):
        self.win.find_clients, self.win.pid_alive = self.saved

    def tools(self, clock):
        return nvr_ui_mcp.Tools(make_backend=lambda: self.backend, lock=NullLock(), make_guard=clock.guard)

    def test_attach_refuses_while_user_active(self):
        c = FakeClock(now=1_000_000, last_input=1_000_000 - 30_000)
        tools = self.tools(c)
        with self.assertRaisesRegex(core.UserActive, "사용자 사용 중"):
            nvr_ui_mcp.call(tools, "attach", {})
        self.assertIsNone(tools.session, "사용자 사용 중이면 붙지 않는다")

    def test_attach_detaches_without_closing_on_human_input(self):
        c = FakeClock(last_input=0)
        tools = self.tools(c)
        nvr_ui_mcp.call(tools, "attach", {})
        self.assertIsNotNone(tools.session.guard)
        c.now += 4_000
        c.input()
        c.now += 500
        with self.assertRaises(core.UserActive):
            nvr_ui_mcp.call(tools, "click", {"target": "e11"})
        self.assertFalse([e for e in self.backend.log if e[0] in ("click", "close_window")],
                         "사람 입력 뒤에는 클릭하지 않고, attach 한 앱은 닫지 않는다")
        self.assertIsNone(tools.session, "떼었다")

    def test_cli_reattach_keeps_saved_baseline(self):
        c = FakeClock(now=1_000_000, last_input=1_000_000 - 5_000)  # 도구 자신의 입력이 5초 전
        tools = self.tools(c)
        tools.attach(7, guard_since=1_000_000 - 5_000)  # 앞 실행의 기준점 — 다시 2분을 요구하지 않는다
        self.assertEqual(tools.session.guard.since, 1_000_000 - 5_000)
        c.now += 1_000
        nvr_ui_mcp.call(tools, "snapshot", {})


if __name__ == "__main__":
    unittest.main()
