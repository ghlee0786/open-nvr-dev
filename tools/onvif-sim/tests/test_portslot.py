"""portslot.py 시험 — NVR_DEV_LOCK_DIR 를 임시 폴더로 두어 실제 슬롯을 쓰지 않는다.
다른 프로세스와의 배타성은 파이썬 자식 프로세스로 본다(C++ 쪽은 port_slot_test.cpp, PowerShell 쪽은 tests/portslot).

  python -m unittest discover -s tools/onvif-sim/tests -p test_portslot.py -v
"""
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
SIM_DIR = HERE.parent
sys.path.insert(0, str(SIM_DIR))
import portslot  # noqa: E402

# 자식: 슬롯을 잡고 프로세스 할당기에서 포트 하나를 받은 뒤 쥔 채로 기다린다(부모가 kill 한다).
CHILD = r"""
import os, sys, time
sys.path.insert(0, sys.argv[1])
import portslot
slot, lock = portslot.acquire_slot()
port = portslot.take_ports()
out = os.path.join(sys.argv[2], "held")
with open(out + ".tmp", "w") as f:
    f.write(f"{slot} {port}")
os.replace(out + ".tmp", out)
time.sleep(60)
"""


def wait_until(pred, timeout=30.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(0.02)
    return pred()


def in_block(port, slot, b):
    return portslot.block_base(slot, b) <= port < portslot.block_base(slot, b) + portslot.BLOCK_SIZE


class PortSlotTest(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory(prefix="portslot-test-")
        self.addCleanup(self._tmp.cleanup)  # 정리는 뒤에 넣은 것부터 — 할당기 close 뒤에 지운다
        self.locks = Path(self._tmp.name) / "locks"
        self.out = Path(self._tmp.name) / "out"
        self.out.mkdir()
        self._env = {k: os.environ.get(k) for k in ("NVR_DEV_LOCK_DIR", "NVR_PORT_BASE")}
        self.real_locks = portslot.lock_dir()  # 임시 폴더로 바꾸기 전 — hold_real_test_blocks 가 쓴다
        os.environ["NVR_DEV_LOCK_DIR"] = str(self.locks)
        os.environ.pop("NVR_PORT_BASE", None)
        self._children = []

    def tearDown(self):
        for p in self._children:
            p.kill()
            p.wait()
        for k, v in self._env.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v

    def hold_real_test_blocks(self, timeout=240.0):
        """실제 포트를 bind 해 보는 시험의 첫 줄. 이 시험들은 임시 잠금 폴더로 슬롯 0 의 블록 0 · 1 과 슬롯 49 의 블록 전부에서
        포트를 bind 하는데, 실제 잠금 폴더는 그 블록이 비었다고 보아 동시에 도는 다른 검사의 시험 프로세스(자기 슬롯 블록이 차면
        슬롯 0 블록 0 부터 넘어온다)가 같은 포트를 받을 수 있다. 시험 동안 실제 잠금 폴더에서 그 블록을 모두 쥔다(port_slot_test.cpp
        의 holdRealTestBlocks 와 같다). 일부만 쥔 채 기다리지 않는다 — 서로 기다리다 멈추지 않게 모두 놓고 다시 시도한다."""
        blocks = [(0, 0), (0, 1)] + [(portslot.SLOT_COUNT - 1, b) for b in range(portslot.BLOCKS_PER_SLOT)]
        end = time.monotonic() + timeout
        while True:
            got = []
            for s, b in blocks:
                h = portslot.try_lock(portslot._block_path(self.real_locks, s, b))
                if h is None:
                    break
                got.append(h)
            if len(got) == len(blocks):
                for h in got:
                    self.addCleanup(h.close)
                return
            for h in got:
                h.close()
            if time.monotonic() > end:
                self.fail(f"포트 블록을 {timeout:.0f}초 안에 잡지 못했다 — 다른 시험 프로세스가 놓지 않는다: {self.real_locks}")
            time.sleep(0.2)

    def start_child(self, port_base=None):
        env = dict(os.environ)
        env.pop("NVR_PORT_BASE", None)
        if port_base is not None:
            env["NVR_PORT_BASE"] = str(port_base)
        p = subprocess.Popen([sys.executable, "-c", CHILD, str(SIM_DIR), str(self.out)], env=env)
        self._children.append(p)
        held = self.out / "held"
        got = []

        # Windows 는 os.replace 로 막 생긴 파일을 백신 · 색인기가 잠깐 쥐어 열기가 PermissionError 일 수 있다
        # (부하 · 동시 실행에서 드러났다) — 읽힐 때까지 기다린다.
        def read_held():
            try:
                got[:] = map(int, held.read_text().split())
            except (FileNotFoundError, PermissionError):
                return False
            return True

        self.assertTrue(wait_until(read_held), "자식이 슬롯을 잡지 못했다")
        slot, port = got
        return p, slot, port

    def test_layout(self):
        self.assertEqual(portslot.slot_base(7), 22800)
        self.assertEqual(portslot.block_base(7, 0), 22900)
        self.assertEqual(portslot.block_base(7, 5) + portslot.BLOCK_SIZE, portslot.slot_base(8))
        self.assertEqual(portslot.slot_base(portslot.SLOT_COUNT - 1) + portslot.SLOT_SIZE - 1, 39999)
        self.assertEqual(portslot.lock_dir(), self.locks)
        self.assertEqual(portslot.OFFSETS["sim_discovery"], 15)
        self.assertTrue(all(v < portslot.SCRIPT_PORTS for v in portslot.OFFSETS.values()))

    def test_env_port_base(self):
        self.assertIsNone(portslot.env_port_base())
        os.environ["NVR_PORT_BASE"] = "22800"
        self.assertEqual(portslot.env_port_base(), 22800)
        os.environ["NVR_PORT_BASE"] = "abc"
        self.assertIsNone(portslot.env_port_base())

    def test_lock_is_exclusive_and_keeps_file(self):
        path = self.locks / "port-slots" / "slot-03.lock"
        a = portslot.try_lock(path)
        self.assertIsNotNone(a)
        self.assertIsNone(portslot.try_lock(path), "같은 프로세스의 두 번째 열기도 사용 중이어야 한다")
        a.close()
        self.assertTrue(path.exists(), "잠금 파일은 지우지 않는다")
        with portslot.try_lock(path) as b:
            self.assertIsNotNone(b)

    def test_acquire_slot_skips_held_and_fails_when_full(self):
        held = []
        for expect in range(1, portslot.SLOT_COUNT):
            slot, h = portslot.acquire_slot()
            self.assertEqual(slot, expect)  # 슬롯 0 은 사람이 돌리는 데모 몫이라 기본으로는 잡지 않는다
            held.append(h)
        with self.assertRaisesRegex(RuntimeError, "slot-49.lock"):
            portslot.acquire_slot()
        slot, h = portslot.acquire_slot(first=0)
        self.assertEqual(slot, 0)
        for x in held + [h]:
            x.close()

    def test_child_holds_until_killed(self):
        self.hold_real_test_blocks()
        p, slot, port = self.start_child()
        self.assertEqual(slot, 1)
        self.assertTrue(in_block(port, 0, 0), port)
        mine, h = portslot.acquire_slot()
        self.assertEqual(mine, 2)
        s, b, first, bh = portslot.acquire_block()
        self.assertEqual((s, b), (0, 1), "자식이 쥔 블록을 건너뛰어야 한다")
        slot_path = self.locks / "port-slots" / f"slot-{slot:02d}.lock"
        self.assertIsNone(portslot.try_lock(slot_path))
        p.kill()
        p.wait()

        def free():
            x = portslot.try_lock(slot_path)
            if x:
                x.close()
            return x is not None
        self.assertTrue(wait_until(free, 10))
        h.close()
        bh.close()

    def test_aligned_port_base_prefers_that_slot(self):
        self.hold_real_test_blocks()
        last = portslot.SLOT_COUNT - 1
        _, _, port = self.start_child(portslot.slot_base(last))
        self.assertTrue(in_block(port, last, 0), port)

    def test_unaligned_port_base_uses_slot_order(self):
        self.hold_real_test_blocks()
        _, _, port = self.start_child(portslot.slot_base(portslot.SLOT_COUNT - 1) + 1)
        self.assertTrue(in_block(port, 0, 0), port)

    def test_allocator_never_repeats_and_moves_to_next_block(self):
        self.hold_real_test_blocks()
        last = portslot.SLOT_COUNT - 1  # 다른 실행이 거의 쓰지 않는 끝 슬롯 — 실제 할당기와 bind 확인이 겹치지 않게
        alloc = portslot.PortAllocator(self.locks, last)
        self.addCleanup(alloc.close)
        seen, blocks = set(), set()
        for _ in range(portslot.BLOCK_SIZE * portslot.BLOCKS_PER_SLOT + 10):
            p = alloc.take()
            self.assertNotIn(p, seen)
            seen.add(p)
            off = (p - portslot.FIRST_PORT) % portslot.SLOT_SIZE
            self.assertGreaterEqual(off, portslot.SCRIPT_PORTS, "스크립트 구역의 포트를 내주었다")
            blocks.add(((p - portslot.FIRST_PORT) // portslot.SLOT_SIZE, (off - portslot.SCRIPT_PORTS) // portslot.BLOCK_SIZE))
        self.assertTrue({(last, b) for b in range(portslot.BLOCKS_PER_SLOT)} <= blocks)
        self.assertIn((0, 0), blocks, "선호 슬롯이 차면 슬롯 0 의 블록으로 넘어가야 한다")

    def test_allocator_skips_ports_in_use(self):
        self.hold_real_test_blocks()
        alloc = portslot.PortAllocator(self.locks, portslot.SLOT_COUNT - 1)
        self.addCleanup(alloc.close)
        first = alloc.take()
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as t, \
                socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as u, \
                socket.socket(socket.AF_INET, socket.SOCK_STREAM) as mid:
            t.bind(("127.0.0.1", first + 1))
            u.bind(("127.0.0.1", first + 2))
            self.assertEqual(alloc.take(), first + 3, "TCP · UDP 어느 쪽이든 bind 중인 포트는 건너뛴다")
            mid.bind(("127.0.0.1", first + 6))
            self.assertEqual(alloc.take(5), first + 7, "연속 구간 가운데에 쓰는 포트가 끼면 그 뒤에서 찾는다")

    def test_allocator_skips_wildcard_listener(self):
        self.hold_real_test_blocks()
        # 다른 프로그램이 0.0.0.0:P 로 듣는 포트 — Windows 는 127.0.0.1:P bind 를 허락하지만 연결은 그 프로그램에 닿는다
        alloc = portslot.PortAllocator(self.locks, portslot.SLOT_COUNT - 1)
        self.addCleanup(alloc.close)
        first = alloc.take()
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as any_:
            any_.bind(("0.0.0.0", first + 1))  # listen 은 방화벽 확인 창을 띄울 수 있어 bind 만(같은 충돌)
            self.assertEqual(alloc.take(), first + 2)

    def test_allocator_thread_safe(self):
        self.hold_real_test_blocks()
        alloc = portslot.PortAllocator(self.locks, portslot.SLOT_COUNT - 1)
        self.addCleanup(alloc.close)
        got = [[] for _ in range(4)]

        def work(out):
            for _ in range(40):
                out.append(alloc.take())
        threads = [threading.Thread(target=work, args=(g,)) for g in got]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        self.assertEqual(len({p for g in got for p in g}), 160)


if __name__ == "__main__":
    unittest.main()
