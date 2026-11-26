"""외부 프로그램(mediamtx · ffmpeg) 위치, 반복 영상 · 스냅샷 생성(setup), mediamtx 설정.

실행 중에는 재인코딩하지 않는다(개발 PC 4코어로 카메라 10대 × 스트림 2~3개 실시간 인코딩은 버티지 못한다) —
setup 때 스트림마다 반복 영상을 한 번 만들어 두고 up 때는 `-c copy` 로 송출만 한다.
"""
import json
import os
import re
import shutil
import subprocess
import time
from pathlib import Path

import portslot

HERE = Path(__file__).resolve().parent
EXE = ".exe" if os.name == "nt" else ""


class SimError(RuntimeError):
    pass


def find_deps():
    """cmake/NvrDeps.cmake 와 같은 규칙: NVR_DEPS 환경 변수 → 위 폴더로 올라가며 nvr-deps."""
    env = os.environ.get("NVR_DEPS")
    if env and Path(env).is_dir():
        return Path(env)
    for d in HERE.parents:
        if (d / "nvr-deps").is_dir():
            return d / "nvr-deps"
    return None


def tool(name):
    """name = ffmpeg | ffprobe | mediamtx. nvr-deps 에 없으면 PATH(리눅스 패키지 설치)를 본다."""
    deps = find_deps()
    if deps:
        p = deps / ("mediamtx" if name == "mediamtx" else "ffmpeg/bin") / (name + EXE)
        if p.is_file():
            return str(p)
    found = shutil.which(name)
    if found:
        return found
    raise SimError(f"{name} 를 찾지 못했다 — nvr-deps(NVR_DEPS 환경 변수 또는 위 폴더의 nvr-deps)나 PATH 에 둔다")


def load_config(path):
    with open(path, encoding="utf-8") as f:
        cfg = json.load(f)
    cfg["_path"] = str(Path(path).resolve())
    return cfg


# config 의 전역 포트 항목 → 계약 2 의 슬롯 오프셋 이름(항목이 없을 때의 기본값). 카메라 k(1부터)는 camera + k.
PORT_KEYS = {"control_port": "sim_control", "rtsp_port": "sim_rtsp", "rtp_port": "sim_rtp",
             "mediamtx_api_port": "sim_mediamtx_api", "discovery_port": "sim_discovery"}


RTSPS_OFFSET = 16


def tls_files(cfg):
    """config "tls": {"cert", "key"} → 절대 경로 dict. 없으면 None. 상대 경로는 config 파일 기준."""
    t = cfg.get("tls")
    if not t:
        return None
    here = Path(cfg.get("_path", ".")).parent
    return {k: str((here / t[k]).resolve()) for k in ("cert", "key")}


def apply_port_base(cfg, base):
    """config 의 포트 값(기준 포트에서의 오프셋)을 base 를 더한 실제 포트로 바꾼다(cfg 를 그대로 고친다)."""
    def port(off, what):
        # 오프셋은 슬롯의 스크립트 구역 [0,100) 안 — 그 밖은 시험 프로세스용 블록(계약 1)이라 남과 겹친다.
        if not (isinstance(off, int) and 0 <= off < portslot.SCRIPT_PORTS):
            raise SimError(f"{what} 의 포트 오프셋 {off!r} 가 0..{portslot.SCRIPT_PORTS - 1} 밖이다")
        if not 0 < base + off <= 65535:
            raise SimError(f"기준 포트 {base} + {what} 오프셋 {off} 가 포트 범위 밖이다")
        return base + off

    for key, name in PORT_KEYS.items():
        cfg[key] = port(cfg.get(key, portslot.OFFSETS[name]), key)
    if cfg.get("tls"):  # RTSPS 포트(V10) — 이름 붙은 오프셋 표(계약 2)에 없는 빈 자리 16 을 기본으로 쓴다
        cfg["rtsps_port"] = port(cfg.get("rtsps_port", RTSPS_OFFSET), "rtsps_port")
    for k, cam in enumerate(cfg["cameras"], 1):
        cam["port"] = port(cam.get("port", portslot.OFFSETS["camera"] + k), f"{cam['id']} port")
    if cfg["rtp_port"] % 2:  # mediamtx 는 RTP 짝수 · RTCP 는 그다음 포트만 받는다
        raise SimError(f"RTP 포트 {cfg['rtp_port']} 가 홀수다 — 기준 포트를 짝수로 준다")
    return cfg


def media_dir(cfg):
    if cfg.get("media_dir"):
        return Path(cfg["media_dir"])
    deps = find_deps()
    if not deps:
        raise SimError("nvr-deps 폴더를 찾지 못했다 — NVR_DEPS 환경 변수로 알려 주거나 config 에 media_dir 을 둔다")
    return deps / "sim-media"


def run_dir(cfg):
    """실행 중 파일(mediamtx 설정 · 로그 · 상태) — 제어 포트별로 나눠 여러 구성이 함께 돌 수 있게 한다.
    제어 포트는 슬롯 · 블록 잠금으로 실행마다 다르고, up 은 이 폴더의 up.lock 을 쥔 채 돈다."""
    return media_dir(cfg) / f"run-{cfg['control_port']}"


def variants(stream):
    """스트림의 기본 설정 + variants(일부 값만 바꾼 것) — SetVideoEncoderConfiguration 이 고를 수 있는 미리 만든 영상들."""
    base = {k: v for k, v in stream.items() if k != "variants"}
    return [base] + [{**base, **v} for v in stream.get("variants", [])]


def gop_frames(v):
    return max(1, round(v["gop_s"] * v["fps"]))


def media_file(mdir, cam, v):
    """영상 파일 이름에 인코딩 값을 모두 넣는다 — config 를 바꾸면 새 이름이 되어 setup 이 다시 만든다."""
    name = (f"{cam['id']}_{v['name']}_{v['codec']}_{v['width']}x{v['height']}_{v['fps']}fps"
            f"_g{gop_frames(v)}_{v['kbps']}k_{cam.get('loop_s', 30)}s_{cam.get('scene', 'testsrc2').split('=')[0]}.mp4")
    return Path(mdir) / name


def snapshot_file(mp4):
    return Path(mp4).with_suffix(".jpg")


def pick_encoders(ffmpeg):
    out = subprocess.run([ffmpeg, "-hide_banner", "-encoders"], capture_output=True, text=True).stdout
    names = {line.split()[1] for line in out.splitlines() if len(line.split()) > 1}
    enc = {"h264": next((e for e in ("libopenh264", "libx264") if e in names), None),
           "h265": next((e for e in ("libkvazaar", "libx265") if e in names), None)}
    return enc


def encoder_args(encoder, v):
    k, g = v["kbps"], gop_frames(v)
    # 카메라처럼 B 프레임 없이 GOP 고정(키프레임 간격 = gop_s)으로 만든다.
    if encoder == "libopenh264":
        return ["-c:v", encoder, "-b:v", f"{k}k", "-g", str(g), "-allow_skip_frames", "0"]
    if encoder == "libx264":
        return ["-c:v", encoder, "-preset", "veryfast", "-b:v", f"{k}k", "-maxrate", f"{k}k", "-bufsize", f"{2 * k}k",
                "-g", str(g), "-keyint_min", str(g), "-sc_threshold", "0", "-bf", "0"]
    if encoder == "libkvazaar":
        # 기본 preset 은 B 프레임 · GOP 64 고정이고 -b:v 를 무시한다.
        return ["-c:v", encoder, "-kvazaar-params",
                f"preset=ultrafast,gop=0,bipred=0,period={g},bitrate={k * 1000}"]
    if encoder == "libx265":
        return ["-c:v", encoder, "-preset", "ultrafast", "-b:v", f"{k}k",
                "-x265-params", f"keyint={g}:min-keyint={g}:scenecut=0:bframes=0"]
    raise SimError(f"모르는 인코더 {encoder}")


def find_font():
    cands = []
    if os.name == "nt":
        fonts = Path(os.environ.get("WINDIR", r"C:\Windows")) / "Fonts"
        cands = [fonts / "arial.ttf", fonts / "segoeui.ttf", fonts / "consola.ttf"]
    else:
        cands = [Path(p) for p in ("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                   "/usr/share/fonts/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf")]
    for p in cands:
        if p.is_file():
            # 필터 그래프 안에서는 ':' 가 구분자라 이스케이프한다(C\:/Windows/...).
            return "fontfile='" + str(p).replace("\\", "/").replace(":", "\\:") + "':"
    return ""  # fontconfig 기본 글꼴


# 카메라마다 다른 장면이 되도록 움직이는 물체 색을 돌려 쓴다.
COLORS = ["red", "yellow", "cyan", "magenta", "orange", "lime", "white", "deepskyblue", "violet", "gold"]


def video_filter(cam, index, v, font):
    w, h = v["width"], v["height"]
    color = COLORS[index % len(COLORS)]
    label = re.sub(r"[^A-Za-z0-9 ._/-]", "", f"{cam['id']} {cam.get('manufacturer', '')} {cam.get('model', '')}")
    info = f"{v['name']} {w}x{h} {v['codec'].upper()} {v['fps']}fps GOP {v['gop_s']}s {v['kbps']}kbps"
    fs = max(10, h // 18)
    speed = 80 + 40 * index
    return ",".join([
        # 센서 잡음 — 없으면 단순 장면이 목표 비트레이트의 몇 % 로만 인코딩된다.
        "noise=alls=8:allf=t",
        f"drawbox=x='mod(t*{speed}*iw/640,iw-iw/8)':y='ih/2+sin(t*1.5)*ih/4':w=iw/8:h=ih/7:color={color}:t=fill",
        f"drawbox=x='iw/2+cos(t*0.9)*iw/3':y='mod(t*{speed // 2}*ih/360,ih-ih/10)':w=iw/12:h=ih/10:color=white@0.8:t=fill",
        f"drawtext={font}text='{label}':x=10:y=10:fontsize={fs}:fontcolor=white:box=1:boxcolor=black@0.6",
        f"drawtext={font}text='{info}':x=10:y={10 + fs * 3 // 2}:fontsize={fs}:fontcolor=white:box=1:boxcolor=black@0.6",
        f"drawtext={font}text='%{{pts\\:hms}}':x=10:y=h-{fs * 2}:fontsize={fs}:fontcolor=yellow:box=1:boxcolor=black@0.6",
        "format=yuv420p",
    ])


def _run(cmd, what):
    r = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        raise SimError(f"{what} 실패(종료 코드 {r.returncode}):\n{r.stderr[-2000:]}")


def setup(cfg, log=print):
    """반복 영상과 스냅샷을 만든다. 이미 있는 파일은 건너뛴다. 만든 파일 수를 돌려준다."""
    ffmpeg = tool("ffmpeg")
    tool("mediamtx")  # up 에 필요하니 setup 때 미리 알린다
    mdir = media_dir(cfg)
    mdir.mkdir(parents=True, exist_ok=True)
    # 같은 영상 폴더(nvr-deps/sim-media)를 여러 작업 트리의 시험이 함께 쓴다 — setup 을 한 번에 하나씩 돌려 같은 영상을
    # 동시에 인코딩하지 않게 한다(뒤의 것은 기다렸다가 이미 있는 파일을 건너뛴다).
    lock = portslot.try_lock(mdir / "setup.lock")
    if lock is None:
        log(f"[setup] 다른 setup 이 {mdir} 를 쓰고 있어 끝나기를 기다린다")
        while lock is None:
            time.sleep(0.5)
            lock = portslot.try_lock(mdir / "setup.lock")
    with lock:
        for tmp in mdir.glob("*.tmp"):  # 끊긴 setup 이 남긴 것(잠금을 쥐었으니 지금 쓰는 setup 은 없다)
            tmp.unlink(missing_ok=True)
        return _encode_all(cfg, ffmpeg, mdir, log)


def _encode_all(cfg, ffmpeg, mdir, log):
    enc = pick_encoders(ffmpeg)
    font = find_font()
    made = 0
    for index, cam in enumerate(cfg["cameras"]):
        for stream in cam["streams"]:
            for v in variants(stream):
                out = media_file(mdir, cam, v)
                if not out.is_file():
                    encoder = enc.get(v["codec"])
                    if not encoder:
                        raise SimError(f"ffmpeg 에 {v['codec']} 인코더가 없다(libopenh264/libx264, libkvazaar/libx265)")
                    log(f"[setup] {out.name} 인코딩({encoder})")
                    scene = cam.get("scene", "testsrc2")
                    src = scene + (":" if "=" in scene else "=") + f"size={v['width']}x{v['height']}:rate={v['fps']}"
                    # 같은 sim-media 를 쓰는 setup 이 동시에 돌 수 있어(병렬 시험) 임시 이름에 pid 를 넣는다
                    tmp = out.with_suffix(f".{os.getpid()}.tmp")
                    _run([ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin", "-y",
                          "-f", "lavfi", "-i", src, "-t", str(cam.get("loop_s", 30)),
                          "-vf", video_filter(cam, index, v, font), *encoder_args(encoder, v),
                          "-an", "-movflags", "+faststart", "-f", "mp4", str(tmp)], f"{out.name} 인코딩")
                    os.replace(tmp, out)  # 중간에 끊겨도 반쯤 만든 파일을 '있음' 으로 보지 않게
                    made += 1
                jpg = snapshot_file(out)
                if not jpg.is_file():
                    tmp = jpg.with_suffix(f".{os.getpid()}.tmp")
                    _run([ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin", "-y", "-ss", "1", "-i", str(out),
                          "-frames:v", "1", "-q:v", "3", "-f", "image2", "-c:v", "mjpeg", str(tmp)], f"{jpg.name} 스냅샷")
                    os.replace(tmp, jpg)
                    made += 1
    return made


def missing_media(cfg):
    mdir = media_dir(cfg)
    return [media_file(mdir, cam, v).name for cam in cfg["cameras"] for s in cam["streams"] for v in variants(s)
            if not media_file(mdir, cam, v).is_file() or not snapshot_file(media_file(mdir, cam, v)).is_file()]


def mediamtx_config(cfg, cameras, pub_user, pub_pass, api_port):
    """mediamtx 설정(YAML). 문자열은 json.dumps 로 쓴다 — JSON 문자열은 YAML 의 큰따옴표 스칼라와 같다."""
    q = json.dumps
    bind = cfg.get("bind", "0.0.0.0")
    host = "" if bind in ("0.0.0.0", "") else bind
    lines = [
        "logLevel: warn", "logDestinations: [stdout]",
        "readTimeout: 10s", "writeTimeout: 10s",
        "authMethod: internal", "authInternalUsers:",
        # 송출(ffmpeg)은 이 컴퓨터에서만, 시뮬레이터 전용 계정으로
        f"  - user: {q(pub_user)}", f"    pass: {q(pub_pass)}", '    ips: ["127.0.0.1", "::1"]',
        "    permissions:", "      - action: publish",
        "  - user: any", "    pass:", '    ips: ["127.0.0.1", "::1"]', "    permissions:", "      - action: api",
    ]
    for cam in cameras:
        for u in cam["users"]:
            # 카메라 계정은 자기 카메라 경로만 읽는다(같은 이름 admin 이 카메라마다 비밀번호가 달라도 된다).
            lines += [f"  - user: {q(u['username'])}", f"    pass: {q(u['password'])}", "    ips: []",
                      "    permissions:", "      - action: read", f"        path: {q('~^' + cam['id'] + '/')}"]
    # 수신은 모두 슬롯 포트(api · rtsp · rtp · rtcp)이거나 끈다 — 동시에 도는 다른 시뮬레이터와 겹치는 기본 포트(8554 ·
    # 9997 · 1935 · 8888 · 8889 · 8890 · 9998 · 9999 · 9996 …)를 하나도 열지 않는다. RTSPS · 멀티캐스트 RTP 포트는
    # rtspEncryption "no" · rtspTransports 에 multicast 가 없으면 열리지 않는다.
    lines += [
        "api: true", f"apiAddress: 127.0.0.1:{api_port}",
        "metrics: false", "pprof: false", "playback: false",
        "rtsp: true",
    ]
    tls = tls_files(cfg)
    if tls:
        # RTSPS(V10): 평문 RTSP 와 함께 연다("optional"). RTSPS 의 RTP 는 interleaved 만 — SRTP UDP 포트를 열지 않게
        # 전송을 TCP 로만 둔다.
        lines += ["rtspTransports: [tcp]", 'rtspEncryption: "optional"', f"rtspsAddress: {host}:{cfg['rtsps_port']}",
                  f"rtspServerKey: {q(tls['key'])}", f"rtspServerCert: {q(tls['cert'])}"]
    else:
        lines += ["rtspTransports: [tcp, udp]", 'rtspEncryption: "no"']
    lines += [
        f"rtspAddress: {host}:{cfg['rtsp_port']}",
        f"rtpAddress: {host}:{cfg['rtp_port']}", f"rtcpAddress: {host}:{cfg['rtp_port'] + 1}",
        # 실제 카메라처럼 Digest 만 받는다(평문 Basic 을 받지 않음)
        "rtspAuthMethods: [digest]",
        "rtmp: false", "hls: false", "webrtc: false", "srt: false", "moq: false",
        "paths:", "  all_others:",
    ]
    return "\n".join(lines) + "\n"
