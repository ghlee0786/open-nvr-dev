"""포트 슬롯(계약 1 · 2 · 3) — 한 PC 에서 시험 · 데모 · E2E 가 동시에 돌아도 포트가 겹치지 않게 잠금 파일로 포트 범위를 나눈다.

scripts/lib/NvrPortSlot.psm1 · apps/nvr-server/tests/support/port_slot.cpp 와 같은 잠금 파일 · 같은 공유 모드를 쓴다
(Windows 는 공유 모드 0 으로 연 핸들, Linux 는 flock) — 셋이 서로 배타적이다. 핸들을 쥔 프로세스가 죽으면 OS 가 푼다.

  잠금 폴더 = NVR_DEV_LOCK_DIR → Windows %LOCALAPPDATA%\\nvr-dev · Linux $XDG_RUNTIME_DIR/nvr-dev → $HOME/.cache/nvr-dev
  슬롯 N(0..49) = 포트 [20000 + 400N, +400), 잠금 <잠금 폴더>/port-slots/slot-NN.lock
  오프셋 [0,100) 은 OFFSETS 의 이름 붙은 포트, [100,400) 은 시험 프로세스용 블록 6개(slot-NN-block-B.lock, 50개씩)
"""
import os
import socket
import sys
import threading
from pathlib import Path

FIRST_PORT = 20000
SLOT_SIZE = 400
SLOT_COUNT = 50
SCRIPT_PORTS = 100
BLOCK_SIZE = 50
BLOCKS_PER_SLOT = 6

# 슬롯 안 이름 붙은 오프셋(계약 2). 카메라 k(1부터)는 OFFSETS["camera"] + k.
OFFSETS = {
    "api": 0,
    "media": 1,
    "peer": 2,
    "e2e_driver": 3,
    "node_b_api": 4,
    "node_b_media": 5,
    "node_b_peer": 6,
    "witness_peer": 7,
    "sim_control": 10,
    "sim_rtsp": 11,
    "sim_rtp": 12,
    "sim_mediamtx_api": 14,
    "sim_discovery": 15,
    "camera": 20,
}


def slot_base(n):
    return FIRST_PORT + n * SLOT_SIZE


def block_base(slot, b):
    return slot_base(slot) + SCRIPT_PORTS + b * BLOCK_SIZE


def lock_dir():
    if os.environ.get("NVR_DEV_LOCK_DIR"):
        return Path(os.environ["NVR_DEV_LOCK_DIR"])
    if sys.platform == "win32":
        if os.environ.get("LOCALAPPDATA"):
            return Path(os.environ["LOCALAPPDATA"]) / "nvr-dev"
        raise RuntimeError("포트 슬롯 잠금 폴더를 정하지 못했다 — LOCALAPPDATA 도 NVR_DEV_LOCK_DIR 도 없다")
    if os.environ.get("XDG_RUNTIME_DIR"):
        return Path(os.environ["XDG_RUNTIME_DIR"]) / "nvr-dev"
    return Path.home() / ".cache" / "nvr-dev"


def _slot_path(root, slot):
    return Path(root) / "port-slots" / f"slot-{slot:02d}.lock"


def _block_path(root, slot, b):
    return Path(root) / "port-slots" / f"slot-{slot:02d}-block-{b}.lock"


class _Lock:
    """배타적으로 연 잠금 파일. close() 로 푼다(파일은 지우지 않는다)."""

    def __init__(self, path, handle):
        self.path = path
        self._handle = handle

    def close(self):
        if self._handle is None:
            return
        if sys.platform == "win32":
            import _winapi
            _winapi.CloseHandle(self._handle)
        else:
            os.close(self._handle)
        self._handle = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def try_lock(path):
    """path 를 배타적으로 연다. 다른 곳(이 프로세스 포함)이 쥐고 있으면 None."""
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    if sys.platform == "win32":
        import _winapi
        open_always, file_attribute_normal, sharing_violation, lock_violation = 4, 0x80, 32, 33
        try:
            # 공유 모드 0 · 보안 속성 없음(상속되지 않는 핸들 — 자식이 잠금을 물려 쥐지 않는다)
            h = _winapi.CreateFile(str(path), _winapi.GENERIC_READ | _winapi.GENERIC_WRITE, 0, 0,
                                   open_always, file_attribute_normal, 0)
        except OSError as e:
            if e.winerror in (sharing_violation, lock_violation):
                return None
            raise
        return _Lock(path, h)
    import fcntl
    fd = os.open(path, os.O_RDWR | os.O_CREAT, 0o666)  # 파이썬은 기본으로 상속되지 않는 fd 를 연다
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        os.close(fd)
        return None
    return _Lock(path, fd)


def env_port_base():
    v = os.environ.get("NVR_PORT_BASE", "")
    try:
        n = int(v)
    except ValueError:
        return None
    return n if 0 < n <= 65535 else None


def _aligned_slot(base):
    if base is None or base < FIRST_PORT or (base - FIRST_PORT) % SLOT_SIZE:
        return None
    n = (base - FIRST_PORT) // SLOT_SIZE
    return n if n < SLOT_COUNT else None


def acquire_slot(first=1):
    """슬롯 first..49 중 빈 첫 슬롯을 잠근다 → (slot, handle). 모두 사용 중이면 RuntimeError."""
    root = lock_dir()
    for s in range(first, SLOT_COUNT):
        h = try_lock(_slot_path(root, s))
        if h:
            return s, h
    raise RuntimeError(f"빈 포트 슬롯이 없다 — {root / 'port-slots'} 의 slot-{first:02d}.lock ~ "
                       f"slot-{SLOT_COUNT - 1:02d}.lock 이 모두 사용 중이다")


def _block_order(prefer_slot):
    if prefer_slot is not None and 0 <= prefer_slot < SLOT_COUNT:
        for b in range(BLOCKS_PER_SLOT):
            yield prefer_slot, b
    for s in range(SLOT_COUNT):
        for b in range(BLOCKS_PER_SLOT):
            yield s, b


def acquire_block(prefer_slot=None, root=None, skip=()):
    """빈 블록 하나를 잠근다 → (slot, block, first_port, handle). 모두 사용 중이면 RuntimeError."""
    root = lock_dir() if root is None else Path(root)
    for s, b in _block_order(prefer_slot):
        if (s, b) in skip:
            continue
        h = try_lock(_block_path(root, s, b))
        if h:
            return s, b, block_base(s, b), h
    raise RuntimeError(f"빈 포트 블록이 없다 — {root / 'port-slots'} 의 slot-NN-block-B.lock 이 모두 사용 중이다")


def _bindable(port):
    # SO_REUSEADDR 없이 TCP · UDP 둘 다 bind 되는지 본다. TCP 는 0.0.0.0 으로도 본다 — Windows 는 다른 프로그램이
    # 0.0.0.0:P 로 듣고 있어도 127.0.0.1:P bind 를 허락하고 그 포트 연결은 그 프로그램에 닿는다(port_slot.cpp 와 같다).
    for kind, host in ((socket.SOCK_STREAM, "0.0.0.0"), (socket.SOCK_STREAM, "127.0.0.1"), (socket.SOCK_DGRAM, "127.0.0.1")):
        with socket.socket(socket.AF_INET, kind) as s:
            try:
                s.bind((host, port))
            except OSError:
                return False
    return True


class PortAllocator:
    """블록 잠금으로 포트를 내준다(port_slot.h 의 PortAllocator 와 같은 규칙). 스레드 안전."""

    def __init__(self, root=None, prefer_slot=None):
        self._root = root
        self._prefer = prefer_slot
        self._mu = threading.Lock()
        self._locks = []
        self._held = set()
        self._next = self._end = 0

    def take(self, count=1):
        """연속된 count(≤ BLOCK_SIZE)개가 모두 127.0.0.1 에 TCP · UDP bind 되는 첫 포트."""
        if not 1 <= count <= BLOCK_SIZE:
            raise ValueError(f"count 는 1..{BLOCK_SIZE} 이다")
        with self._mu:
            while True:
                while self._next + count <= self._end:
                    ok = 0
                    while ok < count and _bindable(self._next + ok):
                        ok += 1
                    if ok == count:
                        first = self._next
                        self._next += count
                        return first
                    self._next += ok + 1  # bind 되지 않은 포트 다음부터 다시 본다
                s, b, first, h = acquire_block(self._prefer, self._root, self._held)
                self._locks.append(h)
                self._held.add((s, b))
                self._next, self._end = first, first + BLOCK_SIZE

    def close(self):
        """잡은 블록을 모두 푼다(이미 내준 포트는 더 쓰지 않는다)."""
        with self._mu:
            for h in self._locks:
                h.close()
            self._locks.clear()
            self._held.clear()
            self._next = self._end = 0


_allocator = None
_allocator_mu = threading.Lock()


def take_ports(count=1):
    """프로세스 전역 할당기에서 연속 포트 count 개의 첫 포트. NVR_PORT_BASE 가 슬롯 정렬이면 그 슬롯의 블록을 먼저 쓴다."""
    global _allocator
    with _allocator_mu:
        if _allocator is None:
            _allocator = PortAllocator(lock_dir(), _aligned_slot(env_port_base()))
    return _allocator.take(count)
