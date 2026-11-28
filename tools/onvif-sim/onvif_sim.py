#!/usr/bin/env python3
"""ONVIF 더미 카메라 시뮬레이터 — 실제 카메라 없이 NVR 의 Discovery · 기능 조사 · RTSP 수집 · 이벤트 · PTZ · 장애 대응을 시험한다.

  python onvif_sim.py setup  [--config cameras.json]              반복 영상 · 스냅샷 생성(있으면 건너뜀)
  python onvif_sim.py up     [--config cameras.json] [--cameras N] [--port-base N] [--multicast] [--advertise-host H]
                                                                  mediamtx · ffmpeg 송출 · ONVIF 서버 실행(Ctrl+C 로 정리)
  python onvif_sim.py status [--config cameras.json] [--port-base N]  실행 중인 시뮬레이터 상태
  python onvif_sim.py down   [--config cameras.json] [--port-base N]  실행 중인 시뮬레이터 종료

포트 = 기준 포트 + config 의 오프셋. 기준 포트는 --port-base → 환경 변수 NVR_PORT_BASE → (up 만) 빈 포트 슬롯을 스스로 잡는다.
자세한 내용은 README.md.
"""
import argparse
import json
import os
import secrets
import signal
import socket
import ssl
import subprocess
import sys
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import portslot
import simmedia
from onvif_camera import TOPICS, CameraServer, Camera
from wsdiscovery import Discovery

HERE = Path(__file__).resolve().parent
DEFAULT_CONFIG = HERE / "cameras.json"


def log(msg):
    print(time.strftime("%H:%M:%S"), msg, flush=True)


def pid_alive(pid):
    if os.name == "nt":
        import ctypes
        k32 = ctypes.windll.kernel32
        h = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
        if not h:
            return False
        code = ctypes.c_ulong()
        ok = k32.GetExitCodeProcess(h, ctypes.byref(code))
        k32.CloseHandle(h)
        return bool(ok) and code.value == 259  # STILL_ACTIVE
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


_job = None


def kill_children_with_me():
    """Windows: 이 프로세스가 강제로 죽어도 mediamtx · ffmpeg 가 남지 않게 Job(KILL_ON_JOB_CLOSE)에 넣는다."""
    global _job
    if os.name != "nt":
        return
    import ctypes
    from ctypes import wintypes

    class Basic(ctypes.Structure):
        _fields_ = [("PerProcessUserTimeLimit", ctypes.c_int64), ("PerJobUserTimeLimit", ctypes.c_int64),
                    ("LimitFlags", wintypes.DWORD), ("MinimumWorkingSetSize", ctypes.c_size_t),
                    ("MaximumWorkingSetSize", ctypes.c_size_t), ("ActiveProcessLimit", wintypes.DWORD),
                    ("Affinity", ctypes.c_size_t), ("PriorityClass", wintypes.DWORD),
                    ("SchedulingClass", wintypes.DWORD)]

    class Extended(ctypes.Structure):
        _fields_ = [("BasicLimitInformation", Basic), ("IoInfo", ctypes.c_uint64 * 6),
                    ("ProcessMemoryLimit", ctypes.c_size_t), ("JobMemoryLimit", ctypes.c_size_t),
                    ("PeakProcessMemoryUsed", ctypes.c_size_t), ("PeakJobMemoryUsed", ctypes.c_size_t)]

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.CreateJobObjectW.restype = wintypes.HANDLE
    k32.GetCurrentProcess.restype = wintypes.HANDLE
    k32.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    k32.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    job = k32.CreateJobObjectW(None, None)
    info = Extended()
    info.BasicLimitInformation.LimitFlags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    k32.SetInformationJobObject(job, 9, ctypes.byref(info), ctypes.sizeof(info))  # ExtendedLimitInformation
    if k32.AssignProcessToJobObject(job, k32.GetCurrentProcess()):
        _job = job  # 손잡이가 닫히면(프로세스 종료) 자식이 모두 죽는다


def spawn(cmd, logfile):
    # 자식은 따로 프로세스 그룹에 둔다 — 콘솔 Ctrl+C 가 자식에게 먼저 가면 감독 루프가 그새 다시 띄운다.
    kw = {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP} if os.name == "nt" else {"start_new_session": True}
    return subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=logfile, stderr=logfile, **kw)


def stop_proc(proc, wait=3):
    if proc and proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(wait)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


def http_json(url, data=None, timeout=3):
    req = urllib.request.Request(url, data=json.dumps(data).encode() if data is not None else None,
                                 headers={"Content-Type": "application/json"}, method="POST" if data is not None else "GET")
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read() or b"{}")


class Publisher:
    """스트림 하나의 송출 ffmpeg(반복 영상 → mediamtx, 재인코딩 없음)."""

    def __init__(self, cam, stream):
        self.cam, self.stream = cam, stream
        self.proc = None
        self.retry_at = 0.0
        self.intended_stop = False


class Sim:
    def __init__(self, cfg, multicast=False):
        self.cfg = cfg
        self.multicast = multicast
        self.media_dir = simmedia.media_dir(cfg)
        self.run_dir = simmedia.run_dir(cfg)
        self.rtsp_port = cfg["rtsp_port"]
        # 카메라 구간 암호화(V10): config "tls": {"cert", "key"}(PEM 경로, config 기준 상대 경로 가능)가 있으면 mediamtx 가
        # RTSPS(rtsps_port)도 열고, "https": true 카메라는 ONVIF HTTP 를 TLS 로 연다.
        self.tls = simmedia.tls_files(cfg)
        self.rtsps_port = cfg.get("rtsps_port")
        self.tls_context = None
        if self.tls:
            self.tls_context = ssl.create_default_context(ssl.Purpose.CLIENT_AUTH)
            self.tls_context.minimum_version = ssl.TLSVersion.TLSv1_2
            self.tls_context.load_cert_chain(self.tls["cert"], self.tls["key"])
        self.bind = cfg.get("bind", "0.0.0.0")
        self.advertise_host = self._advertise_host()
        self.ffmpeg = simmedia.tool("ffmpeg")
        self.mediamtx_exe = simmedia.tool("mediamtx")
        self.cameras = {c["id"]: Camera(c, self, i) for i, c in enumerate(cfg["cameras"])}
        self.publishers = [Publisher(cam, s) for cam in self.cameras.values() for s in cam.streams]
        self.servers = {}
        self.mediamtx = None
        self.control = None
        self.discovery = None
        self.supervisor = None
        self.stopping = threading.Event()
        # 감독 루프의 송출 시작 · 정지와 reboot 의 정지가 엇갈리지 않게 한다(정지 직후 감독 루프가 다시 띄우는 일 없이).
        self.publisher_lock = threading.Lock()
        self.pub_user, self.pub_pass = "simpub", secrets.token_hex(8)
        self.state_children = None

    def log(self, msg):
        log(msg)

    def _advertise_host(self):
        h = self.cfg.get("advertise_host", "auto")
        if h != "auto":
            return h
        if self.bind not in ("0.0.0.0", ""):
            return self.bind
        try:  # 기본 경로의 내 주소(실제로 보내지는 않는다)
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
                s.connect(("10.255.255.255", 1))
                return s.getsockname()[0]
        except OSError:
            return "127.0.0.1"

    # --- 시작 · 종료 ----------------------------------------------------------------------------------------
    def start(self):
        missing = simmedia.missing_media(self.cfg)
        if missing:
            raise simmedia.SimError(f"반복 영상이 없다({len(missing)}개, 예: {missing[0]}) — 먼저 "
                                    f"python onvif_sim.py setup --config {self.cfg['_path']}")
        self.run_dir.mkdir(parents=True, exist_ok=True)
        self.logfile = open(self.run_dir / "processes.log", "ab")
        self._start_mediamtx()
        for cam in self.cameras.values():
            self._start_server(cam, initial=True)
        self.control = ThreadingHTTPServer(("127.0.0.1", self.cfg["control_port"]), ControlHandler)
        self.control.daemon_threads = True
        self.control.sim = self
        threading.Thread(target=self.control.serve_forever, daemon=True).start()
        try:
            self.discovery = Discovery(self, "" if self.bind == "0.0.0.0" else self.bind,
                                       self.cfg["discovery_port"], self.multicast)
            self.discovery.start()
            if self.multicast and not self.discovery.multicast:
                log("WS-Discovery: 멀티캐스트 가입 실패 — 유니캐스트 Probe 만 받는다")
        except OSError as e:
            log(f"WS-Discovery 를 열지 못했다({e}) — Discovery 없이 계속한다")
        self.supervisor = threading.Thread(target=self._supervise, daemon=True, name="supervisor")
        self.supervisor.start()
        log(f"시뮬레이터 시작: 카메라 {len(self.cameras)}대 · RTSP {self.advertise_host}:{self.rtsp_port} · "
            f"제어 API http://127.0.0.1:{self.cfg['control_port']}/api/status · WS-Discovery 유니캐스트 "
            f"UDP {self.cfg['discovery_port']}{' + 멀티캐스트 3702' if self.discovery and self.discovery.multicast else ''}")
        for cam in self.cameras.values():
            users = ", ".join(f"{u['username']}/{u['password']}" for u in cam.users.values())
            log(f"  {cam.id} http://{self.advertise_host}:{cam.port}/onvif/device_service  ({users})")

    def _start_mediamtx(self):
        api = self.cfg["mediamtx_api_port"]
        (self.run_dir / "mediamtx.yml").write_text(
            simmedia.mediamtx_config(self.cfg, self.cfg["cameras"], self.pub_user, self.pub_pass, api), encoding="utf-8")
        mlog = open(self.run_dir / "mediamtx.log", "ab")
        self.mediamtx = spawn([self.mediamtx_exe, str(self.run_dir / "mediamtx.yml")], mlog)
        deadline = time.time() + 30  # 바쁜 PC 에서는 백신 검사 등으로 첫 실행이 10초를 넘기도 한다
        while time.time() < deadline:
            if self.mediamtx.poll() is not None:
                break
            try:
                with socket.create_connection(("127.0.0.1", self.rtsp_port), timeout=0.5):
                    return
            except OSError:
                time.sleep(0.2)
        tail = (self.run_dir / "mediamtx.log").read_text(errors="replace")[-1500:]
        stop_proc(self.mediamtx)
        raise simmedia.SimError(f"mediamtx 가 RTSP {self.rtsp_port} 에서 뜨지 않았다(포트를 이미 쓰는지 확인):\n{tail}")

    def _start_server(self, cam, initial=False):
        try:
            srv = CameraServer((self.bind, cam.port), cam, self.tls_context if cam.https else None)
        except OSError as e:
            if initial:
                raise simmedia.SimError(f"{cam.id}: 포트 {cam.port} 를 열지 못했다: {e}")
            return False  # 재부팅 뒤 다시 열 때는 다음 감독 주기에 또 시도한다
        threading.Thread(target=srv.serve_forever, daemon=True, name=f"http-{cam.id}").start()
        self.servers[cam.id] = srv
        return True

    def stop(self):
        self.stopping.set()
        if self.supervisor:  # 감독 루프가 정리 도중 송출 · mediamtx 를 다시 띄우지 않게 먼저 끝낸다
            self.supervisor.join(35)
        if self.discovery:
            self.discovery.stop()
        for srv in list(self.servers.values()):
            srv.stop()
        self.servers.clear()
        for p in self.publishers:
            p.intended_stop = True
            stop_proc(p.proc)
        stop_proc(self.mediamtx)
        if self.control:
            self.control.shutdown()
            self.control.server_close()
        (self.run_dir / "state.json").unlink(missing_ok=True)
        log("시뮬레이터 종료 — 자식 프로세스를 모두 정리했다")

    # --- 감독 루프 ------------------------------------------------------------------------------------------
    def _supervise(self):
        while not self.stopping.wait(0.3):
            now = time.time()
            for cam in self.cameras.values():
                with cam.lock:
                    u = cam.cfg.get("unstable")
                    if u and cam.up and now >= cam.next_glitch:
                        cam.next_glitch = now + u["every_s"]
                        cam.drop_until = now + u["down_s"]
                        log(f"{cam.id}: 불안정 카메라 — 스트림 {u['down_s']}초 끊김")
                    if cam.up:
                        cam.tick_events(now)
                if cam.up and cam.id not in self.servers and self._start_server(cam):
                    log(f"{cam.id}: 재부팅 끝 — ONVIF · RTSP 다시 시작")
            if self.mediamtx.poll() is not None and not self.stopping.is_set():
                log(f"mediamtx 가 종료됐다(코드 {self.mediamtx.returncode}) — 다시 띄운다")
                try:
                    self._start_mediamtx()
                except simmedia.SimError as e:
                    log(str(e))
            with self.publisher_lock:
                for p in self.publishers:
                    self._supervise_publisher(p, now)
            self._write_state()

    def _supervise_publisher(self, p, now):
        cam = p.cam
        want = cam.up and now >= cam.drop_until and p.stream.name not in cam.paused and not self.stopping.is_set()
        running = p.proc is not None and p.proc.poll() is None
        if p.proc is not None and not running:
            if not p.intended_stop:
                log(f"{p.stream.path}: 송출 ffmpeg 가 종료됐다(코드 {p.proc.returncode}) — 2초 뒤 다시 시작")
                p.retry_at = now + 2
            p.proc = None
        if want and p.proc is None and now >= p.retry_at:
            src = p.stream.file(self.media_dir, cam.cfg)
            url = f"rtsp://{self.pub_user}:{self.pub_pass}@127.0.0.1:{self.rtsp_port}/{p.stream.path}"
            p.intended_stop = False
            p.proc = spawn([self.ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin", "-re", "-stream_loop", "-1",
                            "-i", str(src), "-c", "copy", "-f", "rtsp", "-rtsp_transport", "tcp", url], self.logfile)
        elif not want and running:
            p.intended_stop = True
            stop_proc(p.proc)

    def _write_state(self):
        children = sorted([self.mediamtx.pid] + [p.proc.pid for p in self.publishers if p.proc])
        if children != self.state_children:
            self.state_children = children
            state = {"pid": os.getpid(), "control_port": self.cfg["control_port"], "children": children}
            (self.run_dir / "state.json").write_text(json.dumps(state), encoding="utf-8")

    # --- 고장 주입(제어 API · SOAP 이 부른다) --------------------------------------------------------------
    def restart_stream(self, cam_id, name):
        for p in self.publishers:
            if p.cam.id == cam_id and p.stream.name == name and p.proc:
                p.intended_stop = True  # 감독 루프가 새 영상으로 곧 다시 띄운다
                stop_proc(p.proc)

    def reboot(self, cam_id, seconds):
        cam = self.cameras[cam_id]
        cam.reboot_until = time.time() + seconds  # 이제부터 감독 루프는 이 카메라 송출을 다시 띄우지 않는다
        # 감독 루프가 다음 주기에 송출을 멈추기를 기다리면 HTTP 가 닫힌 뒤에도 잠깐 DESCRIBE 가 성공한다
        # (Linux 는 ffprobe 가 빨리 떠서 그 틈에 걸린다). 여기서 직접 멈추고 mediamtx 경로가 닫힐 때까지 본다.
        with self.publisher_lock:
            for p in self.publishers:
                if p.cam is cam and p.proc:
                    p.intended_stop = True
                    stop_proc(p.proc)
        paths = {s.path for s in cam.streams}
        deadline = time.time() + 5
        while time.time() < deadline and any(v["ready"] for k, v in self.ready_paths().items() if k in paths):
            time.sleep(0.05)
        cam.reboot_until = time.time() + seconds  # 중단 시간은 HTTP 를 닫는 때부터 센다
        srv = self.servers.pop(cam_id, None)
        if srv:
            srv.stop()
        cam.reset_after_reboot()
        log(f"{cam_id}: 재부팅 흉내 — {seconds}초 동안 HTTP · RTSP 중단")

    def ready_paths(self):
        """mediamtx 경로 상태: {경로: {"ready", "readers"}}"""
        try:
            items = http_json(f"http://127.0.0.1:{self.cfg['mediamtx_api_port']}/v3/paths/list?itemsPerPage=1000",
                              timeout=1)["items"]
        except (OSError, ValueError, KeyError):
            return {}
        return {i["name"]: {"ready": i.get("ready", False), "readers": len(i.get("readers") or [])} for i in items}

    def status(self):
        paths = self.ready_paths()
        cams, ready = [], True
        for cam in self.cameras.values():
            st = cam.status()
            st["http_listening"] = cam.id in self.servers
            # 준비 = 모든 카메라가 응답하고, 일부러 멈춘(pause) 것 말고는 모든 스트림이 송출 중(끊김 · 재부팅 중이면 아님)
            ready &= st["http_listening"]
            for s in st["streams"]:
                p = next(p for p in self.publishers if p.cam is cam and p.stream.name == s["name"])
                s.update(paths.get(s["path"], {"ready": False, "readers": 0}))
                s["publisher_pid"] = p.proc.pid if p.proc and p.proc.poll() is None else None
                ready &= s["paused"] or (s["ready"] and s["publisher_pid"] is not None)
            cams.append(st)
        return {"pid": os.getpid(), "ready": ready, "rtsp_port": self.rtsp_port,
                "mediamtx_pid": self.mediamtx.pid if self.mediamtx else None,
                "discovery": bool(self.discovery and self.discovery.is_alive()),
                "discovery_port": self.cfg["discovery_port"],
                "discovery_multicast": bool(self.discovery and self.discovery.multicast),
                "cameras": cams}

    def control_action(self, cam_id, action, body):
        cam = self.cameras.get(cam_id)
        if cam is None:
            raise KeyError(f"카메라 {cam_id} 가 없다")
        now = time.time()
        streams = [body["stream"]] if body.get("stream") else [s.name for s in cam.streams]
        if action == "pause":
            cam.paused.update(streams)
            log(f"{cam_id}: 스트림 멈춤 {streams}")
        elif action == "resume":
            cam.paused.difference_update(streams)
            cam.drop_until = 0.0
            log(f"{cam_id}: 스트림 재개 {streams}")
        elif action == "rtp-drop":
            cam.drop_until = now + float(body.get("seconds", 10))
            log(f"{cam_id}: RTP 끊기 {body.get('seconds', 10)}초")
        elif action == "reboot":
            self.reboot(cam_id, float(body.get("seconds", self.cfg.get("reboot_s", 20))))
        elif action == "clock":
            with cam.lock:
                cam.clock_offset = float(body["offset_s"])
            log(f"{cam_id}: 시계 오차 {cam.clock_offset:+.0f}초")
        elif action == "auth-fail":
            with cam.lock:
                cam.force_auth_fail = bool(body.get("enabled", True))
                if body.get("unlock"):
                    cam.locked_until, cam.fail_count = 0.0, 0
            log(f"{cam_id}: 인증 강제 실패 {'켬' if cam.force_auth_fail else '끔'}")
        elif action == "unstable":
            with cam.lock:
                if "every_s" in body:  # 러너 sim 단계는 빈 몸통 {} 을 보낸다 → 끔
                    cam.cfg["unstable"] = {"every_s": float(body["every_s"]), "down_s": float(body["down_s"])}
                    cam.next_glitch = now + cam.cfg["unstable"]["every_s"]
                else:
                    cam.cfg.pop("unstable", None)
                    cam.next_glitch, cam.drop_until = None, 0.0
            log(f"{cam_id}: 불안정 {cam.cfg.get('unstable') or '끔'}")
        elif action == "auto-events":
            with cam.lock:
                if "period_s" in body:  # 러너 sim 단계는 빈 몸통 {} 을 보낸다 → 끔
                    cam.event_period = float(body["period_s"])
                    cam.event_prob = float(body.get("probability", cam.event_prob or 1.0))
                    cam.next_event = now + cam.event_period
                else:
                    cam.next_event = None
            log(f"{cam_id}: 자동 이벤트 {f'{cam.event_period:.0f}초마다' if cam.next_event else '끔'}")
        elif action == "event":
            topic = body.get("topic", "MotionAlarm")
            short = next((k for k, t in TOPICS.items() if topic in (k, t[0])), topic)
            if "state" in body:
                return {"event": cam.emit(short, body["state"], body.get("source"))}
            e = cam.emit(short, None, body.get("source"))  # 상태를 안 주면 true → 3초 뒤 false
            if TOPICS[short][3]:
                with cam.lock:
                    cam.resets.append((now + float(body.get("duration_s", 3)), short, e["source"]))
            return {"event": e}
        elif action == "encoder":
            s = next((x for x in cam.streams if x.name == body.get("stream", cam.streams[0].name)), None)
            if s is None:
                raise KeyError(f"스트림 {body.get('stream')} 가 없다")
            gov = body.get("gov")
            if gov is None and "gop_s" in body:
                gov = round(float(body["gop_s"]) * float(body.get("fps", s.conf["fps"])))
            with cam.lock:
                cam.set_encoder(s, codec=body.get("codec"), width=body.get("width"), height=body.get("height"),
                                fps=body.get("fps"), gov=gov, kbps=body.get("kbps"))
        else:
            raise KeyError(f"모르는 동작 {action}")
        return {"camera": cam.status()}


class ControlHandler(BaseHTTPRequestHandler):
    """제어 API(127.0.0.1 전용, JSON)."""
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass

    def _json(self, status, obj):
        data = json.dumps(obj, ensure_ascii=False, indent=1).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        sim = self.server.sim
        parts = self.path.split("?")[0].strip("/").split("/")
        if parts == ["api", "status"]:
            return self._json(200, sim.status())
        if parts == ["api", "cameras"]:
            return self._json(200, sim.status()["cameras"])
        if len(parts) == 3 and parts[:2] == ["api", "cameras"] and parts[2] in sim.cameras:
            return self._json(200, next(c for c in sim.status()["cameras"] if c["id"] == parts[2]))
        self._json(404, {"error": "없는 경로"})

    def do_POST(self):
        sim = self.server.sim
        raw = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        parts = self.path.split("?")[0].strip("/").split("/")
        try:
            body = json.loads(raw) if raw.strip() else {}
            if parts == ["api", "shutdown"]:
                self._json(200, {"ok": True})
                sim.stopping.set()
                return
            if len(parts) == 4 and parts[:2] == ["api", "cameras"]:
                return self._json(200, {"ok": True, **sim.control_action(parts[2], parts[3], body)})
            self._json(404, {"error": "없는 경로"})
        except KeyError as e:
            self._json(404, {"error": str(e.args[0] if e.args else e)})
        except (ValueError, TypeError) as e:
            self._json(400, {"error": str(e)})
        except Exception as e:  # SOAP Fault(설정 범위 밖) 등
            self._json(400, {"error": getattr(e, "reason", str(e))})


# --- 명령 -------------------------------------------------------------------------------------------------------

def cmd_setup(cfg, args):
    t0 = time.time()
    made = simmedia.setup(cfg, log)
    log(f"setup 끝: 새로 만든 파일 {made}개 ({time.time() - t0:.0f}초) — {simmedia.media_dir(cfg)}")


def cmd_up(cfg, args):
    if args.cameras:
        cfg["cameras"] = cfg["cameras"][:args.cameras]
    try:
        http_json(f"http://127.0.0.1:{cfg['control_port']}/api/status", timeout=1)
        raise simmedia.SimError(f"제어 포트 {cfg['control_port']} 에서 시뮬레이터가 이미 돌고 있다(down 먼저)")
    except (OSError, ValueError):
        pass
    # 실행 폴더를 쥔 채 돈다 — 같은 기준 포트로 두 번째 up 이 떠서 첫 것의 mediamtx.yml · state.json 을 덮어쓰거나
    # 실패하며 지우지 않게 한다.
    run_lock = portslot.try_lock(simmedia.run_dir(cfg) / "up.lock")
    if run_lock is None:
        raise simmedia.SimError(f"{simmedia.run_dir(cfg)} 를 다른 시뮬레이터가 쓰고 있다(같은 기준 포트로 이미 up)")
    with run_lock:
        kill_children_with_me()
        sim = Sim(cfg, args.multicast)
        for sig in ("SIGTERM", "SIGBREAK"):
            if hasattr(signal, sig):
                signal.signal(getattr(signal, sig), lambda *a: sim.stopping.set())
        try:
            sim.start()
            while not sim.stopping.wait(0.5):  # 짧게 끊어 기다려야 Windows 에서 Ctrl+C 가 들어온다
                pass
        except KeyboardInterrupt:
            log("Ctrl+C — 정리한다")
        finally:
            sim.stop()


def cmd_status(cfg, args):
    try:
        st = http_json(f"http://127.0.0.1:{cfg['control_port']}/api/status")
    except (OSError, ValueError):
        print(f"실행 중인 시뮬레이터가 없다(제어 포트 {cfg['control_port']})")
        return 1
    if args.json:
        print(json.dumps(st, ensure_ascii=False, indent=1))
        return 0
    disc = (f"켜짐(UDP :{st['discovery_port']}{' + 멀티캐스트' if st['discovery_multicast'] else ''})"
            if st["discovery"] else "꺼짐")
    print(f"pid {st['pid']} · 준비 {'됨' if st['ready'] else '안 됨'} · RTSP :{st['rtsp_port']} · Discovery {disc}")
    for c in st["cameras"]:
        flags = [f for f, on in (("재부팅중", c["reboot_for_s"] > 0), ("끊김", c["drop_for_s"] > 0),
                                 ("잠금", c["auth"]["locked_for_s"] > 0), ("인증실패강제", c["auth"]["force_fail"]))
                 if on]
        streams = " ".join(f"{s['name']}:{'OK' if s['ready'] else '--'}({s['readers']})" for s in c["streams"])
        print(f"  {c['id']} :{c['port']} {c['manufacturer']} {c['model']} 시계{c['clock_offset_s']:+.0f}s "
              f"구독{c['subscriptions']} {streams} {' '.join(flags)}")
    return 0


def cmd_down(cfg, args):
    state_file = simmedia.run_dir(cfg) / "state.json"
    state = json.loads(state_file.read_text()) if state_file.is_file() else None
    try:
        http_json(f"http://127.0.0.1:{cfg['control_port']}/api/shutdown", {})
        asked = True
    except (OSError, ValueError):
        asked = False
    if state:
        deadline = time.time() + 20
        while asked and pid_alive(state["pid"]) and time.time() < deadline:
            time.sleep(0.2)
        # 응답하지 않거나 늦으면 남은 프로세스를 직접 끝낸다.
        for pid in [state["pid"]] + state["children"]:
            if pid_alive(pid):
                try:
                    os.kill(pid, signal.SIGTERM)
                except OSError:
                    pass
        state_file.unlink(missing_ok=True)
    if not asked and not state:
        print("실행 중인 시뮬레이터가 없다")
        return 1
    log("시뮬레이터를 내렸다")
    return 0


_slot_lock = None  # up 이 스스로 잡은 포트 슬롯 — 프로세스가 끝날 때까지 쥔다(죽으면 OS 가 푼다)


def port_base(args):
    """기준 포트: --port-base → NVR_PORT_BASE(부모가 쥔 슬롯) → up 이면 빈 슬롯(1..49)을 잡아 쥔다."""
    global _slot_lock
    if args.port_base is not None:
        return args.port_base
    base = portslot.env_port_base()
    if base is not None:
        return base
    if args.command != "up":
        raise simmedia.SimError("기준 포트를 모른다 — up 이 알린 기준 포트를 --port-base 로 주거나 NVR_PORT_BASE 를 둔다")
    try:
        slot, _slot_lock = portslot.acquire_slot()
    except RuntimeError as e:
        raise simmedia.SimError(str(e))
    base = portslot.slot_base(slot)
    # mediamtx · ffmpeg 등 자식이 같은 슬롯을 물려받는다(계약 1)
    os.environ["NVR_PORT_BASE"], os.environ["NVR_PORT_SLOT"] = str(base), str(slot)
    log(f"포트 슬롯 {slot}(기준 포트 {base})을 잡았다 — status · down 에는 --port-base {base}")
    return base


def main(argv=None):
    ap = argparse.ArgumentParser(description="ONVIF 더미 카메라 시뮬레이터")
    ap.add_argument("command", choices=["setup", "up", "status", "down"])
    ap.add_argument("--config", default=str(DEFAULT_CONFIG), help="카메라 구성 JSON(기본 cameras.json)")
    ap.add_argument("--cameras", type=int, help="up: 앞에서부터 N대만 띄운다")
    ap.add_argument("--json", action="store_true", help="status: JSON 그대로 출력")
    ap.add_argument("--port-base", type=int,
                    help="기준 포트(config 의 포트 오프셋에 더한다). 없으면 NVR_PORT_BASE, 그것도 없으면 up 이 빈 슬롯을 잡는다")
    ap.add_argument("--multicast", action="store_true",
                    help="up: WS-Discovery 멀티캐스트 239.255.255.250:3702 에도 가입(기본은 유니캐스트 포트만)")
    ap.add_argument("--advertise-host",
                    help="up: 구성의 advertise_host 대신 이 주소를 광고(XAddrs · 미디어 URI) — 루프백 서버의 데모는 127.0.0.1")
    args = ap.parse_args(argv)
    try:
        cfg = simmedia.load_config(args.config)
        if args.command != "setup":
            simmedia.apply_port_base(cfg, port_base(args))
        if args.advertise_host:
            cfg["advertise_host"] = args.advertise_host
        return {"setup": cmd_setup, "up": cmd_up, "status": cmd_status, "down": cmd_down}[args.command](cfg, args) or 0
    except simmedia.SimError as e:
        print(f"오류: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
