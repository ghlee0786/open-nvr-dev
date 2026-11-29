# 실 카메라 시험(scripts/real-camera-smoke.ps1)의 측정 도우미 — ps1 이 하위 명령마다 불러 결과를 JSON 한 줄로 받는다.
#   live      Media 라이브: 첫 프레임까지 시간 · 코덱 · 해상도 · fps · 서버 내부 지연(tx_us − rx_us)
#   playback  Media 재생: 녹화 구간을 1x 로 열어 첫 프레임 · 진행 속도 · seek 뒤 첫 프레임과 시각 오차
#   sse       SSE(/api/v1/events/stream)를 정해진 시간 동안 받아 이벤트를 JSON 줄로 파일에 남긴다(백그라운드로 띄운다)
#   ptz       카메라에 ONVIF PTZ 로 직접 작은 이동 → 원위치(서버에 PTZ REST 가 아직 없다 — 클라이언트 PtzPanel 은 '서버 준비 중')
# 서버 토큰은 환경 변수 NVR_TOKEN 으로 받는다(명령줄 · 로그에 남기지 않는다). 카메라 계정은 --cameras 파일에서 직접 읽고
# 출력에 쓰지 않는다. Media · REST 의 프레임 형식은 .dev/check-playback.py · PRD R13 과 같다.
import argparse
import base64
import datetime
import hashlib
import json
import os
import socket
import ssl
import statistics
import struct
import sys
import time
import urllib.error
import urllib.request

HDR = struct.Struct("<HBBIII")  # magic · type · flags · stream_id · payload_len · reserved
MAGIC = 0x4D4E
HELLO, HELLO_OK, ERROR, OPEN_LIVE, OPEN_PLAYBACK, CONTROL = 1, 2, 3, 10, 11, 12
STREAM_INFO, FRAME, GAP, EOS, PING, PONG = 20, 21, 22, 23, 30, 31

FINGERPRINT = None  # 서버 인증서 SHA-256 지문("AA:BB:…") — 개발 판 서버는 자체 서명이라 체인 대신 지문만 믿는다


def tls_context():
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    return ctx


def check_pin(der, where):
    if FINGERPRINT and hashlib.sha256(der).hexdigest().upper() != FINGERPRINT.replace(":", "").upper():
        raise ssl.SSLError(f"{where} 의 서버 인증서 지문이 다르다")


def rest(api, method, path, body=None, timeout=30):
    req = urllib.request.Request(api + path, method=method, data=None if body is None else json.dumps(body).encode())
    req.add_header("Content-Type", "application/json")
    req.add_header("Authorization", "Bearer " + os.environ.get("NVR_TOKEN", ""))
    with urllib.request.urlopen(req, timeout=timeout, context=tls_context()) as r:
        return json.load(r)


class Media:
    def __init__(self, url, ticket):
        host, port = url.split("://", 1)[1].rsplit(":", 1)
        s = socket.create_connection((host, int(port)), timeout=10)
        if url.startswith("tls://"):
            try:
                s = tls_context().wrap_socket(s)
                check_pin(s.getpeercert(binary_form=True), url)
            except ssl.SSLEOFError:
                # 개발 판 서버는 TLS 공급자 없이 Media 를 평문으로 열면서 tls:// 로 알린다(.dev/check-playback.py 와 같음)
                s = socket.create_connection((host, int(port)), timeout=10)
                self.plain_fallback = True
        self.s = s
        self.send(HELLO, 0, {"proto": 1, "client": "real-camera-smoke", "ticket": ticket})
        t, _, _, p = self.recv()
        if t != HELLO_OK:
            raise RuntimeError("HELLO 거절: " + p.decode(errors="replace"))

    def send(self, t, sid, obj=None):
        payload = b"" if obj is None else json.dumps(obj).encode()
        self.s.sendall(HDR.pack(MAGIC, t, 0, sid, len(payload), 0) + payload)

    def _exact(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.s.recv(n - len(buf))
            if not chunk:
                raise ConnectionError("Media 연결이 끊겼다")
            buf += chunk
        return buf

    def recv(self):
        magic, t, flags, sid, n, _ = HDR.unpack(self._exact(HDR.size))
        if magic != MAGIC:
            raise ValueError("Media magic 이 틀렸다")
        return t, flags, sid, self._exact(n)

    def frames(self, seconds):
        """(받은 시각 단조 s, 헤더 flags, payload) 를 seconds 동안. PING 에는 답하고 ERROR 는 예외로 올린다."""
        deadline = time.monotonic() + seconds
        self.s.settimeout(1.0)
        while time.monotonic() < deadline:
            try:
                t, flags, sid, p = self.recv()
            except socket.timeout:
                continue
            if t == PING:
                self.send(PONG, 0)
            elif t == ERROR:
                raise RuntimeError("Media ERROR: " + p.decode(errors="replace"))
            else:
                yield time.monotonic(), t, flags, p

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass


def frame_meta(flags, p):
    ts_us, fflags, codec = struct.unpack_from("<qIB", p, 0)
    rx = tx = None
    if flags & 1:
        rx, tx = struct.unpack_from("<qq", p, 16)
    return ts_us, fflags, codec, rx, tx


def cmd_live(a):
    out = {"ok": False}
    ep = rest(a.api, "GET", f"/api/v1/cameras/{a.camera}/media-endpoint?mode=live")
    m = Media(ep["endpoints"][0]["url"], ep["ticket"])
    try:
        t0 = time.monotonic()
        m.send(OPEN_LIVE, 1001, {"stream_id": 1001, "camera": a.camera, "stream": a.stream})
        first = None
        stamps, lat, ages, keys = [], [], [], 0
        for at, t, flags, p in m.frames(a.seconds):
            if t == STREAM_INFO:
                info = json.loads(p)
                out.update({k: info.get(k) for k in ("codec", "width", "height", "fps", "profile")})
            elif t == FRAME:
                ts_us, fflags, codec, rx, tx = frame_meta(flags, p)
                if fflags & 0x10:  # CATCH_UP — 구독 직후 GOP 캐시, 지연 · fps 계산에서 뺀다
                    continue
                if first is None:
                    first = at
                stamps.append(ts_us)
                keys += fflags & 1
                if rx is not None and tx is not None:
                    lat.append((tx - rx) / 1000.0)
                ages.append(time.time() * 1000 - ts_us / 1000.0)
        if first is None:
            out["error"] = f"{a.seconds}초 안에 프레임이 오지 않았다"
            return out
        out["first_frame_ms"] = round((first - t0) * 1000)
        out["frames"] = len(stamps)
        out["keyframes"] = keys
        if len(stamps) > 1 and stamps[-1] > stamps[0]:
            out["fps_measured"] = round((len(stamps) - 1) / ((stamps[-1] - stamps[0]) / 1e6), 1)
        if lat:
            out["server_latency_ms_p50"] = round(statistics.median(lat), 1)
            out["server_latency_ms_max"] = round(max(lat), 1)
        # 프레임 시각(서버가 매긴 UTC)과 이 PC 시계의 차 — 같은 PC 라 수집 → 표시 경로 전체 지연의 근삿값
        out["frame_age_ms_p50"] = round(statistics.median(ages))
        out["ok"] = keys > 0
        if not out["ok"]:
            out["error"] = "키 프레임이 없다"
        return out
    finally:
        m.close()


def cmd_playback(a):
    out = {"ok": False}
    start = a.start_us
    ep = rest(a.api, "GET", f"/api/v1/cameras/{a.camera}/media-endpoint?mode=playback&from={a.from_us}&to={a.to_us}")
    m = Media(ep["endpoints"][0]["url"], ep["ticket"])
    try:
        t0 = time.monotonic()
        m.send(OPEN_PLAYBACK, 1, {"stream_id": 1, "cameras": [a.camera], "start_us": start, "speed": 1.0})
        shown = []  # (도착 단조 s, ts_us) — display_from_us 이전 프레임은 빼고
        display_from = None
        for at, t, flags, p in m.frames(a.seconds):
            if t == STREAM_INFO:
                info = json.loads(p)
                out["codec"] = info.get("codec")
                display_from = info.get("display_from_us", display_from)
            elif t == FRAME:
                ts_us = frame_meta(flags, p)[0]
                if display_from is None or ts_us >= display_from:
                    shown.append((at, ts_us))
            elif t in (EOS, GAP) and not shown:
                out["error"] = "재생 시작에서 " + ("EOS" if t == EOS else "GAP") + ": " + p.decode(errors="replace")
                return out
        if not shown:
            out["error"] = f"{a.seconds}초 안에 재생 프레임이 오지 않았다"
            return out
        out["first_frame_ms"] = round((shown[0][0] - t0) * 1000)
        out["start_error_ms"] = round((shown[0][1] - start) / 1000)
        # 1x 확인: 첫 프레임 뒤 벽시계 경과 대비 프레임 시각 경과(1.0 이 정상, 서버가 페이싱한다)
        wall = shown[-1][0] - shown[0][0]
        if wall > 0.5:
            out["speed_ratio"] = round((shown[-1][1] - shown[0][1]) / 1e6 / wall, 2)
        out["frames"] = len(shown)

        target = a.seek_us
        t1 = time.monotonic()
        m.send(CONTROL, 1, {"stream_id": 1, "op": "seek", "value": target})
        seek_first = None
        for at, t, flags, p in m.frames(a.seconds):
            if t == STREAM_INFO:
                display_from = json.loads(p).get("display_from_us", display_from)
            elif t == FRAME:
                ts_us = frame_meta(flags, p)[0]
                # seek 전에 보낸 프레임이 송신 큐에 남아 이어 올 수 있다 — 앞 프레임의 연속보다 목표에 가까운 것부터 본다
                if abs(ts_us - target) < abs(ts_us - shown[-1][1]) and (display_from is None or ts_us >= display_from):
                    seek_first = (at, ts_us)
                    break
        if seek_first is None:
            out["error"] = "seek 뒤 목표 근처 프레임이 오지 않았다"
            return out
        out["seek_first_frame_ms"] = round((seek_first[0] - t1) * 1000)
        out["seek_error_ms"] = round((seek_first[1] - target) / 1000)
        ratio = out.get("speed_ratio")
        out["ok"] = ratio is not None and 0.8 <= ratio <= 1.25 and abs(out["seek_error_ms"]) <= 3000
        if not out["ok"]:
            out["error"] = f"1x 진행 비율 {ratio} 또는 seek 오차 {out['seek_error_ms']} ms 가 범위 밖"
        return out
    finally:
        m.close()


def cmd_sse(a):
    req = urllib.request.Request(a.api + "/api/v1/events/stream")
    req.add_header("Authorization", "Bearer " + os.environ.get("NVR_TOKEN", ""))
    req.add_header("Accept", "text/event-stream")
    deadline = time.monotonic() + a.seconds
    with open(a.out, "a", encoding="utf-8") as f, urllib.request.urlopen(req, timeout=10, context=tls_context()) as r:
        event = None
        while time.monotonic() < deadline:
            try:
                line = r.readline()
            except socket.timeout:
                continue
            if not line:
                break
            line = line.decode("utf-8", "replace").rstrip("\r\n")
            if line.startswith("event:"):
                event = line[6:].strip()
            elif line.startswith("data:"):
                try:
                    data = json.loads(line[5:].strip())
                except ValueError:
                    data = line[5:].strip()
                f.write(json.dumps({"at_us": int(time.time() * 1e6), "event": event, "data": data}, ensure_ascii=False) + "\n")
                f.flush()
            elif not line:
                event = None
    return {"ok": True}


# ---------------------------------------------------------------- ONVIF PTZ(카메라에 직접)
WSSE = "http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd"
WSU = "http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd"


def soap(url, body, user, password, offset_ms):
    nonce = os.urandom(16)
    created = (datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(milliseconds=offset_ms)).strftime("%Y-%m-%dT%H:%M:%SZ")
    digest = base64.b64encode(hashlib.sha1(nonce + created.encode() + password.encode()).digest()).decode()
    header = (f'<s:Header><wsse:Security s:mustUnderstand="1" xmlns:wsse="{WSSE}" xmlns:wsu="{WSU}"><wsse:UsernameToken>'
              f"<wsse:Username>{user}</wsse:Username><wsse:Password Type=\"http://docs.oasis-open.org/wss/2004/01/"
              f"oasis-200401-wss-username-token-profile-1.0#PasswordDigest\">{digest}</wsse:Password>"
              f"<wsse:Nonce EncodingType=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-soap-message-security-1.0"
              f"#Base64Binary\">{base64.b64encode(nonce).decode()}</wsse:Nonce><wsu:Created>{created}</wsu:Created>"
              "</wsse:UsernameToken></wsse:Security></s:Header>")
    env = ('<?xml version="1.0" encoding="UTF-8"?><s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope" '
           'xmlns:tptz="http://www.onvif.org/ver20/ptz/wsdl" xmlns:tt="http://www.onvif.org/ver10/schema">'
           f"{header}<s:Body>{body}</s:Body></s:Envelope>")
    req = urllib.request.Request(url, data=env.encode(), headers={"Content-Type": "application/soap+xml; charset=utf-8"})
    try:
        with urllib.request.urlopen(req, timeout=8) as r:
            return r.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as e:
        raise RuntimeError(f"{body.split('>', 1)[0].lstrip('<')} → HTTP {e.code}") from None


def ptz_position(xml):
    import xml.etree.ElementTree as ET
    root = ET.fromstring(xml)
    pos = {}
    for el in root.iter():
        tag = el.tag.rsplit("}", 1)[-1]
        # MoveStatus 아래에도 같은 이름(<PanTilt>IDLE</PanTilt>)이 있다 — 좌표 속성이 있는 Position 쪽만 본다
        if el.get("x") is None:
            continue
        if tag == "PanTilt":
            pos["pan"], pos["tilt"] = float(el.get("x", "nan")), float(el.get("y", "nan"))
        elif tag == "Zoom":
            pos["zoom"] = float(el.get("x"))
    return pos


def cmd_ptz(a):
    cams = json.load(open(a.cameras, encoding="utf-8-sig"))["cameras"]
    cam = next(c for c in cams if c["id"] == a.id)
    user, pw = cam["user"], cam["password"]
    tok = f"<tptz:ProfileToken>{a.profile}</tptz:ProfileToken>"
    call = lambda body: soap(a.ptz_url, body, user, pw, a.time_offset_ms)
    out = {"ok": False}
    before = ptz_position(call(f"<tptz:GetStatus>{tok}</tptz:GetStatus>"))
    out["before"] = before
    move = lambda x: call(f'<tptz:ContinuousMove>{tok}<tptz:Velocity><tt:PanTilt x="{x}" y="0"/></tptz:Velocity></tptz:ContinuousMove>')
    stop = lambda: call(f"<tptz:Stop>{tok}<tptz:PanTilt>true</tptz:PanTilt><tptz:Zoom>true</tptz:Zoom></tptz:Stop>")
    move(a.speed)
    time.sleep(a.move_s)
    stop()
    time.sleep(1.0)
    moved = ptz_position(call(f"<tptz:GetStatus>{tok}</tptz:GetStatus>"))
    out["moved"] = moved
    # 원위치: 위치를 알면 AbsoluteMove, 모르면 같은 시간만큼 반대로
    if "pan" in before:
        pt = f'<tt:PanTilt x="{before["pan"]}" y="{before["tilt"]}"/>'
        zm = f'<tt:Zoom x="{before["zoom"]}"/>' if "zoom" in before else ""
        try:
            call(f"<tptz:AbsoluteMove>{tok}<tptz:Position>{pt}{zm}</tptz:Position></tptz:AbsoluteMove>")
            out["return"] = "AbsoluteMove"
        except RuntimeError:
            move(-a.speed)
            time.sleep(a.move_s)
            stop()
            out["return"] = "ContinuousMove 반대"
    else:
        move(-a.speed)
        time.sleep(a.move_s)
        stop()
        out["return"] = "ContinuousMove 반대"
    time.sleep(3.0)
    after = ptz_position(call(f"<tptz:GetStatus>{tok}</tptz:GetStatus>"))
    out["after"] = after
    if "pan" in before and "pan" in moved and "pan" in after:
        out["moved_by"] = round(abs(moved["pan"] - before["pan"]), 4)
        out["return_error"] = round(abs(after["pan"] - before["pan"]), 4)
        out["ok"] = out["moved_by"] > 0.001 and out["return_error"] <= max(0.01, out["moved_by"] * 0.2)
        if not out["ok"]:
            out["error"] = f"이동 {out['moved_by']} · 원위치 오차 {out['return_error']}"
    else:
        # 위치를 알리지 않는 카메라 — 명령이 모두 받아들여졌는지만 본다
        out["ok"] = True
        out["note"] = "GetStatus 에 위치가 없어 명령 수락만 확인"
    return out


def _ptz_call(a):
    cams = json.load(open(a.cameras, encoding="utf-8-sig"))["cameras"]
    cam = next(c for c in cams if c["id"] == a.id)
    tok = f"<tptz:ProfileToken>{a.profile}</tptz:ProfileToken>"
    return tok, (lambda body: soap(a.ptz_url, body, cam["user"], cam["password"], a.time_offset_ms))


def cmd_ptz_get(a):
    """e2e 실 카메라 시나리오 앞: 지금 위치만 읽는다(움직이지 않음)."""
    tok, call = _ptz_call(a)
    pos = ptz_position(call(f"<tptz:GetStatus>{tok}</tptz:GetStatus>"))
    return {"ok": "pan" in pos, "position": pos}


def cmd_ptz_restore(a):
    """e2e 실 카메라 시나리오 뒤(실패여도): 앞에서 읽은 값으로 AbsoluteMove → 다시 읽기. 설정(프리셋 등)은 쓰지 않는다."""
    tok, call = _ptz_call(a)
    pt = f'<tt:PanTilt x="{a.pan}" y="{a.tilt}"/>'
    zm = f'<tt:Zoom x="{a.zoom}"/>' if a.zoom is not None else ""
    call(f"<tptz:Stop>{tok}<tptz:PanTilt>true</tptz:PanTilt><tptz:Zoom>true</tptz:Zoom></tptz:Stop>")
    call(f"<tptz:AbsoluteMove>{tok}<tptz:Position>{pt}{zm}</tptz:Position></tptz:AbsoluteMove>")
    time.sleep(a.settle_s)
    after = ptz_position(call(f"<tptz:GetStatus>{tok}</tptz:GetStatus>"))
    err = abs(after.get("pan", float("nan")) - a.pan) if "pan" in after else None
    return {"ok": err is not None and err <= 0.01, "after": after, "pan_error": err}


def main():
    global FINGERPRINT
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("live", "playback", "sse"):
        p = sub.add_parser(name)
        p.add_argument("--api", required=True)
        p.add_argument("--fingerprint")
        p.add_argument("--seconds", type=float, default=6)
    sub.choices["live"].add_argument("--camera", required=True)
    sub.choices["live"].add_argument("--stream", default="main")
    pb = sub.choices["playback"]
    pb.add_argument("--camera", required=True)
    for k in ("--from-us", "--to-us", "--start-us", "--seek-us"):
        pb.add_argument(k, type=int, required=True)
    sub.choices["sse"].add_argument("--out", required=True)
    pt = sub.add_parser("ptz")
    pt.add_argument("--cameras", required=True)
    pt.add_argument("--id", required=True)
    pt.add_argument("--ptz-url", required=True)
    pt.add_argument("--profile", required=True)
    pt.add_argument("--time-offset-ms", type=int, default=0)
    pt.add_argument("--speed", type=float, default=0.3)
    pt.add_argument("--move-s", type=float, default=0.6)
    for name in ("ptz-get", "ptz-restore"):
        q = sub.add_parser(name)
        q.add_argument("--cameras", required=True)
        q.add_argument("--id", required=True)
        q.add_argument("--ptz-url", required=True)
        q.add_argument("--profile", required=True)
        q.add_argument("--time-offset-ms", type=int, default=0)
    rs = sub.choices["ptz-restore"]
    rs.add_argument("--pan", type=float, required=True)
    rs.add_argument("--tilt", type=float, required=True)
    rs.add_argument("--zoom", type=float)
    rs.add_argument("--settle-s", type=float, default=4.0)
    a = ap.parse_args()
    FINGERPRINT = getattr(a, "fingerprint", None)
    fn = {"live": cmd_live, "playback": cmd_playback, "sse": cmd_sse, "ptz": cmd_ptz, "ptz-get": cmd_ptz_get,
          "ptz-restore": cmd_ptz_restore}[a.cmd]
    try:
        out = fn(a)
    except Exception as e:  # 결과 표에 실패 이유로 남긴다
        out = {"ok": False, "error": f"{type(e).__name__}: {e}"}
    print(json.dumps(out, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
