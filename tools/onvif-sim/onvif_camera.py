"""ONVIF 카메라 한 대: 상태 · 인증(WS-Security UsernameToken · HTTP Digest · 잠금) · SOAP 1.2 서비스 · HTTP 서버.

응답은 문자열로 만든다(xml.etree 는 접두어를 마음대로 바꿔 ONVIF 클라이언트들이 기대하는 tt:/tds: 접두어가 사라진다).
요청은 xml.etree 로 읽고 요소는 로컬 이름으로 찾는다(클라이언트마다 접두어가 다르다).
"""
import base64
import hashlib
import hmac
import itertools
import random
import re
import secrets
import socket
import threading
import time
import traceback
import uuid
import xml.etree.ElementTree as ET
from collections import deque
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import quote, unquote

import simmedia

NS = {
    "s": "http://www.w3.org/2003/05/soap-envelope",
    "xs": "http://www.w3.org/2001/XMLSchema",
    "wsa": "http://www.w3.org/2005/08/addressing",
    "wsnt": "http://docs.oasis-open.org/wsn/b-2",
    "wstop": "http://docs.oasis-open.org/wsn/t-1",
    "wsrf-rw": "http://docs.oasis-open.org/wsrf/rw-2",
    "tt": "http://www.onvif.org/ver10/schema",
    "ter": "http://www.onvif.org/ver10/error",
    "tns1": "http://www.onvif.org/ver10/topics",
    "tds": "http://www.onvif.org/ver10/device/wsdl",
    "trt": "http://www.onvif.org/ver10/media/wsdl",
    "tr2": "http://www.onvif.org/ver20/media/wsdl",
    "tptz": "http://www.onvif.org/ver20/ptz/wsdl",
    "timg": "http://www.onvif.org/ver20/imaging/wsdl",
    "tev": "http://www.onvif.org/ver10/events/wsdl",
    "tmd": "http://www.onvif.org/ver10/deviceIO/wsdl",
    "trc": "http://www.onvif.org/ver10/recording/wsdl",
    "tse": "http://www.onvif.org/ver10/search/wsdl",
    "trp": "http://www.onvif.org/ver10/replay/wsdl",
}
ENVELOPE_NS = " ".join(f'xmlns:{p}="{u}"' for p, u in NS.items())

# 서비스 키 → (접두어, 경로). device · media 는 모든 카메라에 있고 나머지는 config 의 services 로 켠다.
SERVICES = {
    "device": ("tds", "/onvif/device_service"),
    "media": ("trt", "/onvif/media_service"),
    "media2": ("tr2", "/onvif/media2_service"),
    "ptz": ("tptz", "/onvif/ptz_service"),
    "imaging": ("timg", "/onvif/imaging_service"),
    "events": ("tev", "/onvif/event_service"),
    "deviceio": ("tmd", "/onvif/deviceio_service"),
    "recording": ("trc", "/onvif/recording_service"),
    "search": ("tse", "/onvif/search_service"),
    "replay": ("trp", "/onvif/replay_service"),
}
NS_TO_SERVICE = {NS[p]: k for k, (p, _) in SERVICES.items()}
# Renew · Unsubscribe 는 WS-BaseNotification 네임스페이스로 온다(구독 관리자 = 이벤트 서비스).
NS_TO_SERVICE[NS["wsnt"]] = "events"

TOPIC_DIALECT = "http://www.onvif.org/ver10/tev/topicExpression/ConcreteSet"
_ANALYTICS_SOURCE = [("VideoSourceConfigurationToken", "tt:ReferenceToken"),
                     ("VideoAnalyticsConfigurationToken", "tt:ReferenceToken"), ("Rule", "xs:string")]
# 짧은 이름 → (토픽, Source 항목, Data 항목, 상태형(property) 여부)
TOPICS = {
    "MotionAlarm": ("tns1:VideoSource/MotionAlarm", [("Source", "tt:ReferenceToken")], ("State", "xs:boolean"), True),
    "CellMotion": ("tns1:RuleEngine/CellMotionDetector/Motion", _ANALYTICS_SOURCE, ("IsMotion", "xs:boolean"), True),
    "FieldDetector": ("tns1:RuleEngine/FieldDetector/ObjectsInside", _ANALYTICS_SOURCE, ("IsInside", "xs:boolean"), True),
    "LineCrossed": ("tns1:RuleEngine/LineDetector/Crossed", _ANALYTICS_SOURCE, ("ObjectId", "xs:integer"), False),
    "Tamper": ("tns1:VideoSource/GlobalSceneChange/ImagingService", [("Source", "tt:ReferenceToken")],
               ("State", "xs:boolean"), True),
    "DigitalInput": ("tns1:Device/Trigger/DigitalInput", [("InputToken", "tt:ReferenceToken")],
                     ("LogicalState", "xs:boolean"), True),
}
_RULES = {"CellMotion": "MyMotionDetectorRule", "FieldDetector": "MyFieldDetector1", "LineCrossed": "MyLineDetector1"}

PTZ_SPACES = "http://www.onvif.org/ver10/tptz/"
PTZ_SPEED = 0.25  # 속도 1 일 때 초당 이동량(일반 공간 -1..1)
SKEW_LIMIT_S = 300  # WS-Security Created 허용 오차(실제 카메라 기본값과 같은 ±5분)
VIDEO_SOURCE = "VideoSource_1"
VSC = "VideoSourceConfig_1"
PTZ_CONFIG = "PTZConfig_1"
RECORDING = "Recording_1"


# --- XML 도우미 ---------------------------------------------------------------------------------------------------

def esc(s):
    return str(s).replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace('"', "&quot;")


def local(tag):
    return tag.rsplit("}", 1)[-1]


def ns_of(tag):
    return tag[1:].split("}")[0] if tag.startswith("{") else ""


def child(el, *names):
    for name in names:
        if el is None:
            return None
        el = next((c for c in el if local(c.tag) == name), None)
    return el


def children(el, name):
    return [] if el is None else [c for c in el if local(c.tag) == name]


def text(el, *names, default=None):
    el = child(el, *names)
    return default if el is None or el.text is None else el.text.strip()


def num(el, *names, default=None):
    t = text(el, *names)
    return default if t in (None, "") else float(t)


def bool_text(b):
    return "true" if b else "false"


def iso(t):
    return datetime.fromtimestamp(t, timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.") + f"{int(t * 1000) % 1000:03d}Z"


def parse_iso(s):
    d = datetime.fromisoformat(s.strip().replace("Z", "+00:00"))
    return (d if d.tzinfo else d.replace(tzinfo=timezone.utc)).timestamp()


_DURATION = re.compile(r"^P(?:(\d+)D)?(?:T(?:(\d+)H)?(?:(\d+)M)?(?:(\d+(?:\.\d+)?)S)?)?$")


def parse_duration(s):
    m = _DURATION.match(s.strip())
    if not m:
        raise ValueError(s)
    d, h, mi, sec = m.groups()
    return int(d or 0) * 86400 + int(h or 0) * 3600 + int(mi or 0) * 60 + float(sec or 0)


def rng(tag, lo, hi):
    return f"<tt:{tag}><tt:Min>{lo:g}</tt:Min><tt:Max>{hi:g}</tt:Max></tt:{tag}>"


def resolution(w, h, tag="tt:Resolution"):
    return f"<{tag}><tt:Width>{w}</tt:Width><tt:Height>{h}</tt:Height></{tag}>"


class Fault(Exception):
    """SOAP 1.2 Fault. code = Sender|Receiver, subcodes = ('ter:InvalidArgVal', 'ter:NoProfile') 처럼 바깥부터."""

    def __init__(self, code, subcodes, reason):
        super().__init__(reason)
        self.code, self.subcodes, self.reason = code, subcodes, reason

    def xml(self):
        sub = ""
        for s in reversed(self.subcodes):
            sub = f"<s:Subcode><s:Value>{s}</s:Value>{sub}</s:Subcode>"
        return (f"<s:Fault><s:Code><s:Value>s:{self.code}</s:Value>{sub}</s:Code>"
                f'<s:Reason><s:Text xml:lang="en">{esc(self.reason)}</s:Text></s:Reason></s:Fault>')

    def http_status(self):
        # SOAP 1.2 HTTP 바인딩: Sender → 400, Receiver → 500
        return 400 if self.code == "Sender" else 500


def invalid_arg(sub, reason):
    return Fault("Sender", ("ter:InvalidArgVal", sub), reason)


def not_supported(reason):
    return Fault("Receiver", ("ter:ActionNotSupported",), reason)


class AuthFailed(Exception):
    def __init__(self, wsse, reason, count=True, stale=False):
        super().__init__(reason)
        self.wsse, self.reason, self.count, self.stale = wsse, reason, count, stale


def envelope(body, header=""):
    head = f"<s:Header>{header}</s:Header>" if header else ""
    return f'<?xml version="1.0" encoding="UTF-8"?><s:Envelope {ENVELOPE_NS}>{head}<s:Body>{body}</s:Body></s:Envelope>'


# 동작 표: (네임스페이스, 로컬 이름) → (서비스 키, 처리 함수, 인증 없이 허용)
OPS = {}


def op(service, name, pre_auth=False, ns=None):
    def deco(fn):
        OPS[(NS[ns or SERVICES[service][0]], name)] = (service, fn, pre_auth)
        return fn
    return deco


class Ctx:
    """요청 하나의 맥락 — 응답에 넣는 주소는 클라이언트가 닿은 host 로 만든다(실제 카메라는 자기 IP 를 쓴다)."""

    def __init__(self, cam, host, path):
        self.host, self.path = host, path
        # https · rtsps 카메라(카메라 구간 암호화 V10)는 자기 주소를 그 scheme 으로 알린다.
        self.base = f"{'https' if cam.https else 'http'}://{host}:{cam.port}"
        self.rtsp = f"rtsps://{host}:{cam.sim.rtsps_port}" if cam.rtsps else f"rtsp://{host}:{cam.sim.rtsp_port}"

    def url(self, service):
        return self.base + SERVICES[service][1]


class Stream:
    def __init__(self, cam, cfg):
        self.name = cfg["name"]
        self.variants = simmedia.variants(cfg)
        self.variant = self.variants[0]
        v = self.variant
        # 카메라가 보고하는 설정(SetVideoEncoderConfiguration 이 바꾼 값). 실제 송출 영상은 variant.
        self.conf = {"codec": v["codec"], "width": v["width"], "height": v["height"], "fps": v["fps"],
                     "gov": simmedia.gop_frames(v), "kbps": v["kbps"], "quality": 5}
        self.profile = f"Profile_{self.name}"
        self.encoder = f"VideoEncoder_{self.name}"
        self.path = f"{cam.id}/{self.name}"

    def file(self, mdir, cam_cfg):
        return simmedia.media_file(mdir, cam_cfg, self.variant)

    def resolutions(self):
        return sorted({(v["width"], v["height"]) for v in self.variants}, key=lambda r: -r[0] * r[1])

    def codecs(self):
        return sorted({v["codec"] for v in self.variants})


class Subscription:
    def __init__(self, sid, timeout_s, filters):
        self.id, self.timeout_s, self.filters = sid, timeout_s, filters
        self.expires = time.time() + timeout_s
        self.queue = deque(maxlen=1000)

    def wants(self, topic):
        return not self.filters or any(topic.startswith(f) for f in self.filters)


class Camera:
    def __init__(self, cfg, sim, index):
        self.cfg, self.sim, self.index = cfg, sim, index
        self.id, self.port = cfg["id"], cfg["port"]
        self.lock = threading.RLock()
        self.cond = threading.Condition(self.lock)
        self.services = ["device", "media"] + [s for s in cfg.get("services", []) if s in SERVICES]
        self.streams = [Stream(self, s) for s in cfg["streams"]]
        self.users = {u["username"]: u for u in cfg["users"]}
        self.realm = f"{cfg.get('manufacturer', 'ONVIF')} {self.id}"
        # 카메라 구간 암호화(V10): https(ONVIF HTTP 를 TLS 로) · rtsps(스트림 주소를 rtsps:// 로 — 시뮬레이터 tls 필요) ·
        # HTTP Digest 알고리즘(RFC 7616, 기본 MD5 만 — 여럿이면 challenge 를 알고리즘마다 하나씩 준다)
        self.https = bool(cfg.get("https")) and sim.tls is not None
        self.rtsps = bool(cfg.get("rtsps")) and sim.tls is not None
        self.digest_algorithms = list(cfg.get("digest", ["MD5"]))
        self.uuid = str(uuid.uuid5(uuid.NAMESPACE_URL, f"onvif-sim/{cfg.get('serial', self.id)}"))
        # 시계 · 시간 설정
        self.clock_offset = float(cfg.get("clock_offset_s", 0))
        self.dt_type = "NTP" if cfg.get("ntp") else "Manual"
        self.tz = cfg.get("timezone", "KST-9")
        self.ntp = list(cfg.get("ntp", []))
        self.name = cfg.get("name", self.id)
        self.location = cfg.get("location", "")
        self.hostname = cfg.get("hostname", self.id)
        # 인증 · 고장 주입
        self.fail_count = 0
        self.locked_until = 0.0
        self.force_auth_fail = False
        self.nonces = {}
        self.reboot_until = 0.0
        self.drop_until = 0.0
        self.paused = set()
        unstable = cfg.get("unstable")
        self.next_glitch = time.time() + unstable["every_s"] if unstable else None
        # PTZ
        self.ptz_pos = [0.0, 0.0, 0.0]
        self.ptz_vel = [0.0, 0.0, 0.0]
        self.ptz_t = time.time()
        self.ptz_limits = [-1.0, 1.0, -1.0, 1.0]  # PanTiltLimits(일반 공간) — SetConfiguration 이 바꾼다(S22 P3b)
        self.ptz_until = 0.0
        # 설정의 presets 는 시작 때부터 있다(촬영 · e2e 가 SetPreset 없이 이미 있는 프리셋으로 이동만, U-064)
        self.presets = {p["token"]: (p.get("name", p["token"]), [float(x) for x in p.get("position", [0, 0, 0])])
                        for p in cfg.get("presets", [])}
        self.preset_seq = itertools.count(1)
        # 영상 설정
        self.imaging = {"BacklightCompensation": "OFF", "Brightness": 50.0, "ColorSaturation": 50.0, "Contrast": 50.0,
                        "IrCutFilter": "AUTO", "Sharpness": 50.0, "WideDynamicRange": "OFF", "WdrLevel": 50.0,
                        "WhiteBalance": "AUTO"}
        # IO
        io = cfg.get("io", {})
        self.inputs = [f"DigitalInput_{i + 1}" for i in range(io.get("inputs", 0))]
        self.relays = {f"RelayOutput_{i + 1}": "inactive" for i in range(io.get("relays", 0))}
        # 이벤트
        ev = cfg.get("events", {})
        self.topics = [t for t in ev.get("topics", []) if t in TOPICS] if "events" in self.services else []
        self.event_period = ev.get("period_s", 0)
        self.event_prob = ev.get("probability", 0.0)
        self.next_event = time.time() + self.event_period if self.event_period else None
        self.ev_state = {}
        for t in self.topics:
            if TOPICS[t][3]:
                for src in self._sources(t):
                    self.ev_state[(t, src)] = False
        self.resets = []  # (시각, 토픽, source) — 자동 발생한 상태형 이벤트를 몇 초 뒤 false 로
        self.subs = {}
        self.events_out_at = 0.0  # 마지막으로 PullMessages 가 메시지를 내보낸 때(e2e 데모의 「잠잠해짐」 판단)
        self.sub_seq = itertools.count(1)
        self.searches = {}
        self.search_seq = itertools.count(1)

    # --- 시계 ---------------------------------------------------------------------------------------------------
    def now(self):
        return time.time() + self.clock_offset

    def scopes(self):
        fixed = ["onvif://www.onvif.org/type/video_encoder",
                 f"onvif://www.onvif.org/hardware/{quote(self.cfg.get('model', ''))}",
                 f"onvif://www.onvif.org/MAC/{self.cfg.get('mac', '').lower()}"]
        if "ptz" in self.services:
            fixed.append("onvif://www.onvif.org/type/ptz")
        for p in self.cfg.get("profiles", ["S"]):
            fixed.append("onvif://www.onvif.org/Profile/" + ("Streaming" if p == "S" else p))
        conf = [f"onvif://www.onvif.org/name/{quote(self.name)}"]
        if self.location:
            conf.append(f"onvif://www.onvif.org/location/{self.location}")
        return fixed, conf

    @property
    def up(self):
        return time.time() >= self.reboot_until

    # --- 인증 -----------------------------------------------------------------------------------------------
    def challenge(self, stale=False):
        nonce = secrets.token_hex(16)
        now = time.time()
        with self.lock:
            self.nonces = {n: t for n, t in self.nonces.items() if now - t < 300}
            self.nonces[nonce] = now
        out = [f'Digest realm="{self.realm}", qop="auth", nonce="{nonce}", algorithm={a}' + (", stale=TRUE" if stale else "")
               for a in self.digest_algorithms]
        return out[0] if len(out) == 1 else out  # 여럿이면 WWW-Authenticate 헤더를 그만큼 보낸다

    def check_auth(self, headers, token, method, uri):
        """token = UsernameToken 요소(없으면 HTTP Digest). 성공하면 사용자 이름, 실패하면 AuthFailed."""
        authz = headers.get("Authorization", "")
        if token is None and not authz.lower().startswith("digest "):
            raise AuthFailed(False, "authentication required", count=False)
        now = time.time()
        with self.lock:
            if now < self.locked_until:
                raise AuthFailed(token is not None, f"account locked for {self.locked_until - now:.0f}s", count=False)
            try:
                user = self._wsse(token) if token is not None else self._digest(authz, method, uri)
                if self.force_auth_fail:
                    raise AuthFailed(token is not None, "authentication failed (forced)")
            except AuthFailed as e:
                if e.count:
                    self.fail_count += 1
                    lock = self.sim.cfg.get("lockout", {})
                    if self.fail_count >= lock.get("failures", 5):
                        self.locked_until = now + lock.get("seconds", 60)
                        self.fail_count = 0
                        self.sim.log(f"{self.id}: 인증 {lock.get('failures', 5)}회 연속 실패 — "
                                     f"{lock.get('seconds', 60)}초 잠금")
                raise
            self.fail_count = 0
            return user

    def _wsse(self, token):
        name = text(token, "Username", default="")
        pw_el = child(token, "Password")
        user = self.users.get(name)
        if user is None or pw_el is None:
            raise AuthFailed(True, "unknown user")
        given = (pw_el.text or "").strip()
        created = text(token, "Created")
        if created:
            try:
                skew = parse_iso(created) - self.now()
            except ValueError:
                raise AuthFailed(True, "invalid Created")
            if abs(skew) > SKEW_LIMIT_S:
                raise AuthFailed(True, f"Created differs from device clock by {skew:+.0f}s")
        if pw_el.get("Type", "").endswith("#PasswordText"):
            ok = hmac.compare_digest(given.encode(), user["password"].encode())
        else:
            nonce = text(token, "Nonce")
            if not nonce or not created:
                raise AuthFailed(True, "PasswordDigest needs Nonce and Created")
            try:
                raw = base64.b64decode(nonce)
            except ValueError:
                raise AuthFailed(True, "invalid Nonce")
            want = base64.b64encode(hashlib.sha1(raw + created.encode() + user["password"].encode()).digest()).decode()
            ok = hmac.compare_digest(given.encode(), want.encode())
        if not ok:
            raise AuthFailed(True, "wrong password")
        return name

    def _digest(self, authz, method, uri):
        p = {k.lower(): (a if a else b) for k, a, b in re.findall(r'(\w+)=(?:"([^"]*)"|([^,\s]*))', authz[7:])}
        user = self.users.get(p.get("username", ""))
        if p.get("nonce") not in self.nonces:
            raise AuthFailed(False, "stale nonce", count=False, stale=True)
        if user is None:
            raise AuthFailed(False, "unknown user")
        algorithm = p.get("algorithm", "MD5").upper()
        if algorithm not in self.digest_algorithms:
            raise AuthFailed(False, f"digest algorithm {algorithm} not offered")
        h = {"MD5": hashlib.md5, "SHA-256": hashlib.sha256}[algorithm]
        md5 = lambda s: h(s.encode()).hexdigest()  # noqa: E731
        ha1 = md5(f"{user['username']}:{self.realm}:{user['password']}")
        ha2 = md5(f"{method}:{p.get('uri', uri)}")
        if p.get("qop"):
            want = md5(f"{ha1}:{p['nonce']}:{p.get('nc', '')}:{p.get('cnonce', '')}:{p['qop']}:{ha2}")
        else:
            want = md5(f"{ha1}:{p['nonce']}:{ha2}")
        if not hmac.compare_digest(want, p.get("response", "")):
            raise AuthFailed(False, "wrong password")
        return user["username"]

    # --- 요청 처리 ------------------------------------------------------------------------------------------
    def handle_soap(self, path, headers, body, host):
        """(HTTP 상태, 추가 헤더, 응답 본문)"""
        try:
            root = ET.fromstring(body)
            req = next(iter(child(root, "Body")))
        except (ET.ParseError, TypeError, StopIteration):
            if not headers.get("Authorization"):
                # curl --digest 등은 본문 없이 먼저 보내 challenge 를 받는다.
                return 401, {"WWW-Authenticate": self.challenge()}, b""
            f = Fault("Sender", ("ter:WellFormed",), "malformed SOAP request")
            return f.http_status(), {}, envelope(f.xml())
        entry = OPS.get((ns_of(req.tag), local(req.tag)))
        if entry is None or not entry[2]:
            token = child(root, "Header", "Security", "UsernameToken")
            try:
                self.check_auth(headers, token, "POST", path)
            except AuthFailed as e:
                if e.wsse:
                    f = Fault("Sender", ("ter:NotAuthorized",), e.reason)
                    return 400, {}, envelope(f.xml())
                return 401, {"WWW-Authenticate": self.challenge(e.stale)}, envelope(
                    Fault("Sender", ("ter:NotAuthorized",), e.reason).xml())
        try:
            service = entry[0] if entry else NS_TO_SERVICE.get(ns_of(req.tag))
            if entry is None or service not in self.services:
                raise not_supported(f"{local(req.tag)} is not supported by this device")
            with self.lock:
                resp = entry[1](self, Ctx(self, host, path), req)
            return 200, {}, envelope(resp)
        except Fault as f:
            return f.http_status(), {}, envelope(f.xml())
        except Exception as e:  # 시뮬레이터 버그 — 클라이언트에는 Receiver Fault 로
            self.sim.log(f"{self.id}: {local(req.tag)} 처리 오류\n{traceback.format_exc()}")
            f = Fault("Receiver", ("ter:Action",), f"internal error: {e}")
            return 500, {}, envelope(f.xml())

    def handle_snapshot(self, path, headers):
        try:
            self.check_auth(headers, None, "GET", path)
        except AuthFailed as e:
            return 401, {"WWW-Authenticate": self.challenge(e.stale)}, b""
        token = path.rsplit("/", 1)[-1].removesuffix(".jpg")
        stream = next((s for s in self.streams if s.profile == token), None)
        if stream is None:
            return 404, {}, b""
        jpg = simmedia.snapshot_file(stream.file(self.sim.media_dir, self.cfg))
        return 200, {"Content-Type": "image/jpeg"}, jpg.read_bytes()

    # --- 공용 조각 ------------------------------------------------------------------------------------------
    def stream_by(self, profile=None, encoder=None):
        for s in self.streams:
            if (profile and s.profile == profile) or (encoder and s.encoder == encoder):
                return s
        if profile is not None:
            raise invalid_arg("ter:NoProfile", f"no profile {profile}")
        raise invalid_arg("ter:NoConfig", f"no configuration {encoder}")

    def main(self):
        return self.streams[0]

    def vsc_xml(self, tag):
        m = self.main().conf
        return (f'<{tag} token="{VSC}"><tt:Name>{VSC}</tt:Name><tt:UseCount>{len(self.streams)}</tt:UseCount>'
                f'<tt:SourceToken>{VIDEO_SOURCE}</tt:SourceToken>'
                f'<tt:Bounds x="0" y="0" width="{m["width"]}" height="{m["height"]}"/></{tag}>')

    def vec1_xml(self, s, tag):
        c = s.conf
        h264 = (f"<tt:H264><tt:GovLength>{c['gov']}</tt:GovLength><tt:H264Profile>Main</tt:H264Profile></tt:H264>"
                if c["codec"] == "h264" else "")
        return (f'<{tag} token="{s.encoder}"><tt:Name>{s.encoder}</tt:Name><tt:UseCount>1</tt:UseCount>'
                f"<tt:Encoding>{c['codec'].upper()}</tt:Encoding>{resolution(c['width'], c['height'])}"
                f"<tt:Quality>{c['quality']:g}</tt:Quality><tt:RateControl><tt:FrameRateLimit>{c['fps']:g}"
                f"</tt:FrameRateLimit><tt:EncodingInterval>1</tt:EncodingInterval><tt:BitrateLimit>{c['kbps']}"
                f"</tt:BitrateLimit></tt:RateControl>{h264}<tt:Multicast><tt:Address><tt:Type>IPv4</tt:Type>"
                f"<tt:IPv4Address>0.0.0.0</tt:IPv4Address></tt:Address><tt:Port>0</tt:Port><tt:TTL>1</tt:TTL>"
                f"<tt:AutoStart>false</tt:AutoStart></tt:Multicast><tt:SessionTimeout>PT60S</tt:SessionTimeout>"
                f"</{tag}>")

    def vec2_xml(self, s, tag):
        c = s.conf
        return (f'<{tag} token="{s.encoder}" GovLength="{c["gov"]}" Profile="Main"><tt:Name>{s.encoder}</tt:Name>'
                f"<tt:UseCount>1</tt:UseCount><tt:Encoding>{c['codec'].upper()}</tt:Encoding>"
                f"{resolution(c['width'], c['height'])}<tt:RateControl ConstantBitRate=\"false\">"
                f"<tt:FrameRateLimit>{c['fps']:g}</tt:FrameRateLimit><tt:BitrateLimit>{c['kbps']}</tt:BitrateLimit>"
                f"</tt:RateControl><tt:Quality>{c['quality']:g}</tt:Quality></{tag}>")

    def ptz_conf_xml(self, tag):
        gen = PTZ_SPACES
        return (f'<{tag} token="{PTZ_CONFIG}"><tt:Name>{PTZ_CONFIG}</tt:Name><tt:UseCount>{len(self.streams)}'
                f"</tt:UseCount><tt:NodeToken>PTZNode_1</tt:NodeToken>"
                f"<tt:DefaultAbsolutePantTiltPositionSpace>{gen}PanTiltSpaces/PositionGenericSpace"
                f"</tt:DefaultAbsolutePantTiltPositionSpace>"
                f"<tt:DefaultAbsoluteZoomPositionSpace>{gen}ZoomSpaces/PositionGenericSpace"
                f"</tt:DefaultAbsoluteZoomPositionSpace>"
                f"<tt:DefaultRelativePanTiltTranslationSpace>{gen}PanTiltSpaces/TranslationGenericSpace"
                f"</tt:DefaultRelativePanTiltTranslationSpace>"
                f"<tt:DefaultRelativeZoomTranslationSpace>{gen}ZoomSpaces/TranslationGenericSpace"
                f"</tt:DefaultRelativeZoomTranslationSpace>"
                f"<tt:DefaultContinuousPanTiltVelocitySpace>{gen}PanTiltSpaces/VelocityGenericSpace"
                f"</tt:DefaultContinuousPanTiltVelocitySpace>"
                f"<tt:DefaultContinuousZoomVelocitySpace>{gen}ZoomSpaces/VelocityGenericSpace"
                f"</tt:DefaultContinuousZoomVelocitySpace>"
                f'<tt:DefaultPTZSpeed><tt:PanTilt x="1" y="1" space="{gen}PanTiltSpaces/GenericSpeedSpace"/>'
                f'<tt:Zoom x="1" space="{gen}ZoomSpaces/ZoomGenericSpeedSpace"/></tt:DefaultPTZSpeed>'
                f"<tt:DefaultPTZTimeout>PT10S</tt:DefaultPTZTimeout>"
                f"<tt:PanTiltLimits><tt:Range><tt:URI>{gen}PanTiltSpaces/PositionGenericSpace</tt:URI>"
                f"{rng('XRange', *self.ptz_limits[:2])}{rng('YRange', *self.ptz_limits[2:])}</tt:Range></tt:PanTiltLimits>"
                f"<tt:ZoomLimits><tt:Range><tt:URI>{gen}ZoomSpaces/PositionGenericSpace</tt:URI>"
                f"{rng('XRange', 0, 1)}</tt:Range></tt:ZoomLimits></{tag}>")

    def stream_uri(self, ctx, s):
        return f"{ctx.rtsp}/{s.path}"

    def snapshot_uri(self, ctx, s):
        return f"{ctx.base}/onvif/snapshot/{s.profile}.jpg"

    def service_caps(self, key):
        n_in, n_rel = len(self.inputs), len(self.relays)
        audio = 1 if self.cfg.get("audio") else 0
        return {
            "device": '<tds:Capabilities><tds:Network IPFilter="false" ZeroConfiguration="false" IPVersion6="false" '
                      'DynDNS="false" NTP="1" HostnameFromDHCP="false"/><tds:Security UsernameToken="true" '
                      'HttpDigest="true" TLS1.2="false" MaxUsers="8"/><tds:System DiscoveryResolve="true" '
                      'DiscoveryBye="true" RemoteDiscovery="false" SystemBackup="false" SystemLogging="false" '
                      'FirmwareUpgrade="false"/></tds:Capabilities>',
            "media": f'<trt:Capabilities SnapshotUri="true" Rotation="false" VideoSourceMode="false" OSD="false">'
                     f'<trt:ProfileCapabilities MaximumNumberOfProfiles="{len(self.streams)}"/>'
                     f'<trt:StreamingCapabilities RTPMulticast="false" RTP_TCP="true" RTP_RTSP_TCP="true" '
                     f'NonAggregateControl="false" NoRTSPStreaming="false"/></trt:Capabilities>',
            "media2": f'<tr2:Capabilities SnapshotUri="true" Rotation="false" VideoSourceMode="false" OSD="false">'
                      f'<tr2:ProfileCapabilities MaximumNumberOfProfiles="{len(self.streams)}" '
                      f'ConfigurationsSupported="VideoSource VideoEncoder{" PTZ" if "ptz" in self.services else ""}"/>'
                      f'<tr2:StreamingCapabilities RTSPStreaming="true" RTPMulticast="false" RTP_RTSP_TCP="true" '
                      f'NonAggregateControl="false"/></tr2:Capabilities>',
            "ptz": '<tptz:Capabilities EFlip="false" Reverse="false" GetCompatibleConfigurations="false" '
                   'MoveStatus="true" StatusPosition="true"/>',
            "imaging": '<timg:Capabilities ImageStabilization="false" Presets="false"/>',
            "events": '<tev:Capabilities WSSubscriptionPolicySupport="false" WSPullPointSupport="true" '
                      'WSPausableSubscriptionManagerInterfaceSupport="false" PersistentNotificationStorage="false"/>',
            "deviceio": f'<tmd:Capabilities VideoSources="1" VideoOutputs="0" AudioSources="{audio}" AudioOutputs="0" '
                        f'RelayOutputs="{n_rel}" DigitalInputs="{n_in}" SerialPorts="0"/>',
            "recording": '<trc:Capabilities DynamicRecordings="false" DynamicTracks="false" MaxRecordings="1"/>',
            "search": '<tse:Capabilities MetadataSearch="false" GeneralStartEvents="false"/>',
            "replay": '<trp:Capabilities ReversePlayback="false" SessionTimeoutRange="0 600" RTP_RTSP_TCP="true"/>',
        }[key]

    # --- Device ---------------------------------------------------------------------------------------------
    @op("device", "GetSystemDateAndTime", pre_auth=True)
    def get_system_date_and_time(self, ctx, req):
        t = self.now()
        m = re.match(r"^[A-Za-z]+([+-]?\d+)", self.tz)
        local_t = t - int(m.group(1)) * 3600 if m else t  # POSIX TZ: KST-9 = UTC+9

        def dt(tag, v):
            d = datetime.fromtimestamp(v, timezone.utc)
            return (f"<tt:{tag}><tt:Time><tt:Hour>{d.hour}</tt:Hour><tt:Minute>{d.minute}</tt:Minute>"
                    f"<tt:Second>{d.second}</tt:Second></tt:Time><tt:Date><tt:Year>{d.year}</tt:Year>"
                    f"<tt:Month>{d.month}</tt:Month><tt:Day>{d.day}</tt:Day></tt:Date></tt:{tag}>")
        return (f"<tds:GetSystemDateAndTimeResponse><tds:SystemDateAndTime><tt:DateTimeType>{self.dt_type}"
                f"</tt:DateTimeType><tt:DaylightSavings>false</tt:DaylightSavings><tt:TimeZone><tt:TZ>{esc(self.tz)}"
                f"</tt:TZ></tt:TimeZone>{dt('UTCDateTime', t)}{dt('LocalDateTime', local_t)}</tds:SystemDateAndTime>"
                f"</tds:GetSystemDateAndTimeResponse>")

    @op("device", "SetSystemDateAndTime")
    def set_system_date_and_time(self, ctx, req):
        kind = text(req, "DateTimeType", default="Manual")
        tz = text(req, "TimeZone", "TZ")
        if tz:
            self.tz = tz
        if kind == "NTP":
            if not self.ntp:
                raise invalid_arg("ter:NtpServerUndefined", "no NTP server configured")
            self.clock_offset = 0.0  # NTP 로 맞췄다고 본다
        else:
            utc = child(req, "UTCDateTime")
            if utc is not None:
                try:
                    d = datetime(int(text(utc, "Date", "Year")), int(text(utc, "Date", "Month")),
                                 int(text(utc, "Date", "Day")), int(text(utc, "Time", "Hour")),
                                 int(text(utc, "Time", "Minute")), int(text(utc, "Time", "Second")),
                                 tzinfo=timezone.utc)
                except (TypeError, ValueError):
                    raise invalid_arg("ter:InvalidDateTime", "invalid UTCDateTime")
                self.clock_offset = d.timestamp() - time.time()
        self.dt_type = kind
        self.sim.log(f"{self.id}: 시각 설정 {kind} — 시계 오차 {self.clock_offset:+.1f}초")
        return "<tds:SetSystemDateAndTimeResponse/>"

    @op("device", "GetNTP")
    def get_ntp(self, ctx, req):
        items = "".join(
            f"<tt:NTPManual><tt:Type>IPv4</tt:Type><tt:IPv4Address>{esc(a)}</tt:IPv4Address></tt:NTPManual>"
            if re.fullmatch(r"[\d.]+", a) else
            f"<tt:NTPManual><tt:Type>DNS</tt:Type><tt:DNSname>{esc(a)}</tt:DNSname></tt:NTPManual>" for a in self.ntp)
        return (f"<tds:GetNTPResponse><tds:NTPInformation><tt:FromDHCP>false</tt:FromDHCP>{items}"
                f"</tds:NTPInformation></tds:GetNTPResponse>")

    @op("device", "SetNTP")
    def set_ntp(self, ctx, req):
        self.ntp = [text(m, "IPv4Address") or text(m, "DNSname") or text(m, "IPv6Address")
                    for m in children(req, "NTPManual")]
        self.ntp = [a for a in self.ntp if a]
        return "<tds:SetNTPResponse/>"

    @op("device", "GetDeviceInformation")
    def get_device_information(self, ctx, req):
        c = self.cfg
        return (f"<tds:GetDeviceInformationResponse><tds:Manufacturer>{esc(c.get('manufacturer', ''))}"
                f"</tds:Manufacturer><tds:Model>{esc(c.get('model', ''))}</tds:Model><tds:FirmwareVersion>"
                f"{esc(c.get('firmware', ''))}</tds:FirmwareVersion><tds:SerialNumber>{esc(c.get('serial', ''))}"
                f"</tds:SerialNumber><tds:HardwareId>{esc(c.get('hardware_id', ''))}</tds:HardwareId>"
                f"</tds:GetDeviceInformationResponse>")

    @op("device", "GetCapabilities", pre_auth=True)
    def get_capabilities(self, ctx, req):
        cats = [c.text.strip() for c in children(req, "Category") if c.text] or ["All"]
        want = lambda c: "All" in cats or c in cats  # noqa: E731
        has = self.services
        for c in cats:
            if c != "All" and {"Device": "device", "Media": "media", "PTZ": "ptz", "Events": "events",
                               "Imaging": "imaging"}.get(c) not in has:
                raise Fault("Receiver", ("ter:ActionNotSupported", "ter:NoSuchService"), f"no {c} capability")
        out = ""
        if want("Device"):
            out += (f"<tt:Device><tt:XAddr>{ctx.url('device')}</tt:XAddr><tt:Network><tt:IPFilter>false</tt:IPFilter>"
                    f"<tt:ZeroConfiguration>false</tt:ZeroConfiguration><tt:IPVersion6>false</tt:IPVersion6>"
                    f"<tt:DynDNS>false</tt:DynDNS></tt:Network><tt:System><tt:DiscoveryResolve>true"
                    f"</tt:DiscoveryResolve><tt:DiscoveryBye>true</tt:DiscoveryBye><tt:RemoteDiscovery>false"
                    f"</tt:RemoteDiscovery><tt:SystemBackup>false</tt:SystemBackup><tt:SystemLogging>false"
                    f"</tt:SystemLogging><tt:FirmwareUpgrade>false</tt:FirmwareUpgrade><tt:SupportedVersions>"
                    f"<tt:Major>2</tt:Major><tt:Minor>60</tt:Minor></tt:SupportedVersions></tt:System><tt:IO>"
                    f"<tt:InputConnectors>{len(self.inputs)}</tt:InputConnectors><tt:RelayOutputs>{len(self.relays)}"
                    f"</tt:RelayOutputs></tt:IO><tt:Security><tt:TLS1.1>false</tt:TLS1.1><tt:TLS1.2>false</tt:TLS1.2>"
                    f"<tt:OnboardKeyGeneration>false</tt:OnboardKeyGeneration><tt:AccessPolicyConfig>false"
                    f"</tt:AccessPolicyConfig><tt:X.509Token>false</tt:X.509Token><tt:SAMLToken>false</tt:SAMLToken>"
                    f"<tt:KerberosToken>false</tt:KerberosToken><tt:RELToken>false</tt:RELToken></tt:Security>"
                    f"</tt:Device>")
        if want("Events") and "events" in has:
            out += (f"<tt:Events><tt:XAddr>{ctx.url('events')}</tt:XAddr><tt:WSSubscriptionPolicySupport>false"
                    f"</tt:WSSubscriptionPolicySupport><tt:WSPullPointSupport>true</tt:WSPullPointSupport>"
                    f"<tt:WSPausableSubscriptionManagerInterfaceSupport>false"
                    f"</tt:WSPausableSubscriptionManagerInterfaceSupport></tt:Events>")
        if want("Imaging") and "imaging" in has:
            out += f"<tt:Imaging><tt:XAddr>{ctx.url('imaging')}</tt:XAddr></tt:Imaging>"
        if want("Media"):
            out += (f"<tt:Media><tt:XAddr>{ctx.url('media')}</tt:XAddr><tt:StreamingCapabilities><tt:RTPMulticast>"
                    f"false</tt:RTPMulticast><tt:RTP_TCP>true</tt:RTP_TCP><tt:RTP_RTSP_TCP>true</tt:RTP_RTSP_TCP>"
                    f"</tt:StreamingCapabilities></tt:Media>")
        if want("PTZ") and "ptz" in has:
            out += f"<tt:PTZ><tt:XAddr>{ctx.url('ptz')}</tt:XAddr></tt:PTZ>"
        ext = ""
        if "All" in cats:
            if "deviceio" in has:
                ext += (f"<tt:DeviceIO><tt:XAddr>{ctx.url('deviceio')}</tt:XAddr><tt:VideoSources>1</tt:VideoSources>"
                        f"<tt:VideoOutputs>0</tt:VideoOutputs><tt:AudioSources>{1 if self.cfg.get('audio') else 0}"
                        f"</tt:AudioSources><tt:AudioOutputs>0</tt:AudioOutputs><tt:RelayOutputs>{len(self.relays)}"
                        f"</tt:RelayOutputs></tt:DeviceIO>")
            if "recording" in has:
                ext += (f"<tt:Recording><tt:XAddr>{ctx.url('recording')}</tt:XAddr><tt:ReceiverSource>false"
                        f"</tt:ReceiverSource><tt:MediaProfileSource>true</tt:MediaProfileSource><tt:DynamicRecordings>"
                        f"false</tt:DynamicRecordings><tt:DynamicTracks>false</tt:DynamicTracks><tt:MaxStringLength>"
                        f"64</tt:MaxStringLength></tt:Recording>")
            if "search" in has:
                ext += (f"<tt:Search><tt:XAddr>{ctx.url('search')}</tt:XAddr><tt:MetadataSearch>false"
                        f"</tt:MetadataSearch></tt:Search>")
            if "replay" in has:
                ext += f"<tt:Replay><tt:XAddr>{ctx.url('replay')}</tt:XAddr></tt:Replay>"
        if ext:
            out += f"<tt:Extension>{ext}</tt:Extension>"
        return f"<tds:GetCapabilitiesResponse><tds:Capabilities>{out}</tds:Capabilities></tds:GetCapabilitiesResponse>"

    @op("device", "GetServices", pre_auth=True)
    def get_services(self, ctx, req):
        caps = text(req, "IncludeCapability", default="false") == "true"
        out = ""
        for key in self.services:
            prefix = SERVICES[key][0]
            cap = f"<tds:Capabilities>{self.service_caps(key)}</tds:Capabilities>" if caps else ""
            out += (f"<tds:Service><tds:Namespace>{NS[prefix]}</tds:Namespace><tds:XAddr>{ctx.url(key)}</tds:XAddr>"
                    f"{cap}<tds:Version><tt:Major>2</tt:Major><tt:Minor>60</tt:Minor></tds:Version></tds:Service>")
        return f"<tds:GetServicesResponse>{out}</tds:GetServicesResponse>"

    @op("device", "GetScopes")
    def get_scopes(self, ctx, req):
        fixed, conf = self.scopes()
        items = "".join(f"<tds:Scopes><tt:ScopeDef>Fixed</tt:ScopeDef><tt:ScopeItem>{esc(s)}</tt:ScopeItem></tds:Scopes>"
                        for s in fixed)
        items += "".join(f"<tds:Scopes><tt:ScopeDef>Configurable</tt:ScopeDef><tt:ScopeItem>{esc(s)}</tt:ScopeItem>"
                         f"</tds:Scopes>" for s in conf)
        return f"<tds:GetScopesResponse>{items}</tds:GetScopesResponse>"

    @op("device", "SetScopes")
    def set_scopes(self, ctx, req):
        # 설정 가능한 범위는 name · location 만 둔다(고정 범위는 바꿀 수 없다).
        for s in [c.text.strip() for c in children(req, "Scopes") if c.text]:
            m = re.match(r"^onvif://www\.onvif\.org/(name|location)/(.*)$", s)
            if not m:
                raise Fault("Sender", ("ter:OperationProhibited", "ter:ScopeOverwrite"), f"cannot set scope {s}")
            if m.group(1) == "name":
                self.name = unquote(m.group(2))
            else:
                self.location = m.group(2)
        return "<tds:SetScopesResponse/>"

    @op("device", "GetHostname")
    def get_hostname(self, ctx, req):
        return (f"<tds:GetHostnameResponse><tds:HostnameInformation><tt:FromDHCP>false</tt:FromDHCP>"
                f"<tt:Name>{esc(self.hostname)}</tt:Name></tds:HostnameInformation></tds:GetHostnameResponse>")

    @op("device", "GetNetworkInterfaces")
    def get_network_interfaces(self, ctx, req):
        addr = ctx.host if re.fullmatch(r"[\d.]+", ctx.host) else self.sim.advertise_host
        return (f'<tds:GetNetworkInterfacesResponse><tds:NetworkInterfaces token="eth0"><tt:Enabled>true</tt:Enabled>'
                f"<tt:Info><tt:Name>eth0</tt:Name><tt:HwAddress>{esc(self.cfg.get('mac', ''))}</tt:HwAddress>"
                f"<tt:MTU>1500</tt:MTU></tt:Info><tt:IPv4><tt:Enabled>true</tt:Enabled><tt:Config><tt:Manual>"
                f"<tt:Address>{addr}</tt:Address><tt:PrefixLength>24</tt:PrefixLength></tt:Manual>"
                f"<tt:DHCP>false</tt:DHCP></tt:Config></tt:IPv4></tds:NetworkInterfaces>"
                f"</tds:GetNetworkInterfacesResponse>")

    @op("device", "GetUsers")
    def get_users(self, ctx, req):
        items = "".join(f"<tds:User><tt:Username>{esc(u['username'])}</tt:Username><tt:UserLevel>"
                        f"{u.get('level', 'Administrator')}</tt:UserLevel></tds:User>" for u in self.users.values())
        return f"<tds:GetUsersResponse>{items}</tds:GetUsersResponse>"

    @op("device", "SystemReboot")
    def system_reboot(self, ctx, req):
        seconds = self.sim.cfg.get("reboot_s", 20)
        # 응답을 보낸 뒤에 내려가도록 조금 늦춘다.
        threading.Timer(0.3, self.sim.reboot, (self.id, seconds)).start()
        return (f"<tds:SystemRebootResponse><tds:Message>Rebooting in {seconds} seconds</tds:Message>"
                f"</tds:SystemRebootResponse>")

    @op("device", "GetServiceCapabilities", pre_auth=True)
    def device_service_capabilities(self, ctx, req):
        return f"<tds:GetServiceCapabilitiesResponse>{self.service_caps('device')}</tds:GetServiceCapabilitiesResponse>"

    # --- Media(ver10) ---------------------------------------------------------------------------------------
    def profile1_xml(self, s, tag):
        ptz = self.ptz_conf_xml("tt:PTZConfiguration") if "ptz" in self.services else ""
        return (f'<{tag} token="{s.profile}" fixed="true"><tt:Name>{s.name.capitalize()}Stream</tt:Name>'
                f"{self.vsc_xml('tt:VideoSourceConfiguration')}{self.vec1_xml(s, 'tt:VideoEncoderConfiguration')}"
                f"{ptz}</{tag}>")

    @op("media", "GetProfiles")
    def media_get_profiles(self, ctx, req):
        return ("<trt:GetProfilesResponse>" + "".join(self.profile1_xml(s, "trt:Profiles") for s in self.streams)
                + "</trt:GetProfilesResponse>")

    @op("media", "GetProfile")
    def media_get_profile(self, ctx, req):
        s = self.stream_by(profile=text(req, "ProfileToken", default=""))
        return f"<trt:GetProfileResponse>{self.profile1_xml(s, 'trt:Profile')}</trt:GetProfileResponse>"

    @op("media", "GetStreamUri")
    def media_get_stream_uri(self, ctx, req):
        s = self.stream_by(profile=text(req, "ProfileToken", default=""))
        if text(req, "StreamSetup", "Stream", default="RTP-Unicast") != "RTP-Unicast":
            raise invalid_arg("ter:InvalidStreamSetup", "only RTP-Unicast is supported")
        return (f"<trt:GetStreamUriResponse><trt:MediaUri><tt:Uri>{self.stream_uri(ctx, s)}</tt:Uri>"
                f"<tt:InvalidAfterConnect>false</tt:InvalidAfterConnect><tt:InvalidAfterReboot>false"
                f"</tt:InvalidAfterReboot><tt:Timeout>PT0S</tt:Timeout></trt:MediaUri></trt:GetStreamUriResponse>")

    @op("media", "GetSnapshotUri")
    def media_get_snapshot_uri(self, ctx, req):
        s = self.stream_by(profile=text(req, "ProfileToken", default=""))
        return (f"<trt:GetSnapshotUriResponse><trt:MediaUri><tt:Uri>{self.snapshot_uri(ctx, s)}</tt:Uri>"
                f"<tt:InvalidAfterConnect>false</tt:InvalidAfterConnect><tt:InvalidAfterReboot>false"
                f"</tt:InvalidAfterReboot><tt:Timeout>PT0S</tt:Timeout></trt:MediaUri></trt:GetSnapshotUriResponse>")

    @op("media", "GetVideoSources")
    def media_get_video_sources(self, ctx, req):
        m = self.main().conf
        return (f'<trt:GetVideoSourcesResponse><trt:VideoSources token="{VIDEO_SOURCE}"><tt:Framerate>{m["fps"]:g}'
                f"</tt:Framerate>{resolution(m['width'], m['height'])}</trt:VideoSources></trt:GetVideoSourcesResponse>")

    @op("media", "GetAudioSources")
    def media_get_audio_sources(self, ctx, req):
        src = ('<trt:AudioSources token="AudioSource_1"><tt:Channels>1</tt:Channels></trt:AudioSources>'
               if self.cfg.get("audio") else "")
        return f"<trt:GetAudioSourcesResponse>{src}</trt:GetAudioSourcesResponse>"

    @op("media", "GetVideoEncoderConfigurations")
    def media_get_vecs(self, ctx, req):
        return ("<trt:GetVideoEncoderConfigurationsResponse>"
                + "".join(self.vec1_xml(s, "trt:Configurations") for s in self.streams)
                + "</trt:GetVideoEncoderConfigurationsResponse>")

    @op("media", "GetVideoEncoderConfiguration")
    def media_get_vec(self, ctx, req):
        s = self.stream_by(encoder=text(req, "ConfigurationToken", default=""))
        return (f"<trt:GetVideoEncoderConfigurationResponse>{self.vec1_xml(s, 'trt:Configuration')}"
                f"</trt:GetVideoEncoderConfigurationResponse>")

    def _options_stream(self, req):
        tok = text(req, "ConfigurationToken")
        return self.stream_by(encoder=tok) if tok else self.stream_by(profile=text(req, "ProfileToken", default=""))

    @op("media", "GetVideoEncoderConfigurationOptions")
    def media_get_vec_options(self, ctx, req):
        s = self._options_stream(req)
        fps = max(v["fps"] for v in s.variants)
        res = "".join(resolution(w, h, "tt:ResolutionsAvailable") for w, h in s.resolutions())
        h264 = ""
        if "h264" in s.codecs():
            # Media1 스키마에는 H.265 표현이 없다 — H.265 인코더 범위는 Media2 GetVideoEncoderConfigurationOptions 로.
            h264 = (f"<tt:H264>{res}{rng('GovLengthRange', 1, fps * 4)}{rng('FrameRateRange', 1, fps)}"
                    f"{rng('EncodingIntervalRange', 1, 1)}<tt:H264ProfilesSupported>Main</tt:H264ProfilesSupported>"
                    f"<tt:H264ProfilesSupported>High</tt:H264ProfilesSupported></tt:H264>")
            ext = (f"<tt:Extension><tt:H264>{res}{rng('GovLengthRange', 1, fps * 4)}{rng('FrameRateRange', 1, fps)}"
                   f"{rng('EncodingIntervalRange', 1, 1)}<tt:H264ProfilesSupported>Main</tt:H264ProfilesSupported>"
                   f"<tt:H264ProfilesSupported>High</tt:H264ProfilesSupported>{rng('BitrateRange', 64, 16384)}"
                   f"</tt:H264></tt:Extension>")
            h264 += ext
        return (f"<trt:GetVideoEncoderConfigurationOptionsResponse><trt:Options>{rng('QualityRange', 1, 10)}{h264}"
                f"</trt:Options></trt:GetVideoEncoderConfigurationOptionsResponse>")

    @op("media", "SetVideoEncoderConfiguration")
    def media_set_vec(self, ctx, req):
        c = child(req, "Configuration")
        if c is None:
            raise invalid_arg("ter:NoConfig", "Configuration is missing")
        s = self.stream_by(encoder=c.get("token", ""))
        enc = text(c, "Encoding")
        gov = num(c, "H264", "GovLength") or num(c, "H265", "GovLength") or c.get("GovLength")
        self.set_encoder(s, codec=enc.lower() if enc else None, width=num(c, "Resolution", "Width"),
                         height=num(c, "Resolution", "Height"), fps=num(c, "RateControl", "FrameRateLimit"),
                         gov=float(gov) if gov else None, kbps=num(c, "RateControl", "BitrateLimit"),
                         quality=num(c, "Quality"))
        return "<trt:SetVideoEncoderConfigurationResponse/>"

    def set_encoder(self, s, codec=None, width=None, height=None, fps=None, gov=None, kbps=None, quality=None):
        """인코더 설정을 기록하고 가장 가까운 미리 만든 영상으로 바꿔 끼운다(바뀌면 송출을 다시 시작)."""
        c = dict(s.conf)
        if codec in ("hevc",):
            codec = "h265"
        for k, v in (("codec", codec), ("width", width), ("height", height), ("fps", fps), ("gov", gov),
                     ("kbps", kbps), ("quality", quality)):
            if v is not None:
                c[k] = v if k in ("codec", "fps", "quality") else int(v)
        if (c["width"], c["height"]) not in s.resolutions():
            raise invalid_arg("ter:ConfigModify", f"resolution {c['width']}x{c['height']} is not supported")
        if c["codec"] not in s.codecs():
            raise invalid_arg("ter:ConfigModify", f"encoding {c['codec']} is not supported")
        max_fps = max(v["fps"] for v in s.variants)
        if not 1 <= c["fps"] <= max_fps or not 1 <= c["gov"] <= max_fps * 4 or not 64 <= c["kbps"] <= 16384:
            raise invalid_arg("ter:ConfigModify", "value out of range")
        gop_s = c["gov"] / c["fps"]

        def score(v):
            return ((v["codec"] != c["codec"]) * 1e6 + ((v["width"], v["height"]) != (c["width"], c["height"])) * 1e5
                    + abs(v["gop_s"] - gop_s) * 100 + abs(v["fps"] - c["fps"]) + abs(v["kbps"] - c["kbps"]) / 1000)
        best = min(s.variants, key=score)
        s.conf = c
        self.sim.log(f"{self.id}/{s.name}: 인코더 설정 {c['codec']} {c['width']}x{c['height']} {c['fps']:g}fps "
                     f"GOV {c['gov']} {c['kbps']}kbps")
        if best is not s.variant:
            s.variant = best
            self.sim.restart_stream(self.id, s.name)

    # --- Media2(ver20) --------------------------------------------------------------------------------------
    @op("media2", "GetProfiles")
    def media2_get_profiles(self, ctx, req):
        tok = text(req, "Token")
        ptz = self.ptz_conf_xml("tr2:PTZ") if "ptz" in self.services else ""
        out = ""
        for s in ([self.stream_by(profile=tok)] if tok else self.streams):
            out += (f'<tr2:Profiles token="{s.profile}" fixed="true"><tr2:Name>{s.name.capitalize()}Stream</tr2:Name>'
                    f"<tr2:Configurations>{self.vsc_xml('tr2:VideoSource')}{self.vec2_xml(s, 'tr2:VideoEncoder')}"
                    f"{ptz}</tr2:Configurations></tr2:Profiles>")
        return f"<tr2:GetProfilesResponse>{out}</tr2:GetProfilesResponse>"

    @op("media2", "GetStreamUri")
    def media2_get_stream_uri(self, ctx, req):
        s = self.stream_by(profile=text(req, "ProfileToken", default=""))
        if text(req, "Protocol", default="RTSP") not in ("RTSP", "RtspUnicast", "RTP-Unicast"):
            raise invalid_arg("ter:InvalidStreamSetup", "only RTSP is supported")
        return f"<tr2:GetStreamUriResponse><tr2:Uri>{self.stream_uri(ctx, s)}</tr2:Uri></tr2:GetStreamUriResponse>"

    @op("media2", "GetSnapshotUri")
    def media2_get_snapshot_uri(self, ctx, req):
        s = self.stream_by(profile=text(req, "ProfileToken", default=""))
        return f"<tr2:GetSnapshotUriResponse><tr2:Uri>{self.snapshot_uri(ctx, s)}</tr2:Uri></tr2:GetSnapshotUriResponse>"

    @op("media2", "GetVideoEncoderConfigurations")
    def media2_get_vecs(self, ctx, req):
        tok, prof = text(req, "ConfigurationToken"), text(req, "ProfileToken")
        streams = ([self.stream_by(encoder=tok)] if tok else [self.stream_by(profile=prof)] if prof else self.streams)
        return ("<tr2:GetVideoEncoderConfigurationsResponse>"
                + "".join(self.vec2_xml(s, "tr2:Configurations") for s in streams)
                + "</tr2:GetVideoEncoderConfigurationsResponse>")

    @op("media2", "GetVideoEncoderConfigurationOptions")
    def media2_get_vec_options(self, ctx, req):
        s = self._options_stream(req)
        fps = max(v["fps"] for v in s.variants)
        rates = " ".join(str(f) for f in sorted({fps, fps // 2 or 1, 5, 1} | {v["fps"] for v in s.variants},
                                                    reverse=True) if f <= fps)
        res = "".join(resolution(w, h, "tt:ResolutionsAvailable") for w, h in s.resolutions())
        out = "".join(f'<tr2:Options GovLengthRange="1 {fps * 4}" FrameRatesSupported="{rates}" ProfilesSupported="Main">'
                      f"<tt:Encoding>{codec.upper()}</tt:Encoding>{rng('QualityRange', 1, 10)}{res}"
                      f"{rng('BitrateRange', 64, 16384)}</tr2:Options>" for codec in s.codecs())
        return f"<tr2:GetVideoEncoderConfigurationOptionsResponse>{out}</tr2:GetVideoEncoderConfigurationOptionsResponse>"

    @op("media2", "GetServiceCapabilities")
    def media2_caps(self, ctx, req):
        return f"<tr2:GetServiceCapabilitiesResponse>{self.service_caps('media2')}</tr2:GetServiceCapabilitiesResponse>"

    @op("media", "GetServiceCapabilities")
    def media_caps(self, ctx, req):
        return f"<trt:GetServiceCapabilitiesResponse>{self.service_caps('media')}</trt:GetServiceCapabilitiesResponse>"

    # --- PTZ ------------------------------------------------------------------------------------------------
    def _ptz_settle(self):
        """연속 이동을 지금까지 적분해 위치에 반영한다."""
        now = time.time()
        end = min(now, self.ptz_until)
        if end > self.ptz_t:
            for i, (lo, hi) in enumerate((tuple(self.ptz_limits[:2]), tuple(self.ptz_limits[2:]), (0, 1))):
                self.ptz_pos[i] = min(hi, max(lo, self.ptz_pos[i] + self.ptz_vel[i] * PTZ_SPEED * (end - self.ptz_t)))
        self.ptz_t = now
        if now >= self.ptz_until:
            self.ptz_vel = [0.0, 0.0, 0.0]

    def _ptz_profile(self, req):
        self.stream_by(profile=text(req, "ProfileToken", default=""))
        self._ptz_settle()

    def _vector(self, el, base, clamp):
        """PTZVector(PanTilt x y · Zoom x) → [p, t, z]. 빠진 축은 base 값."""
        out = list(base)
        pt, z = child(el, "PanTilt"), child(el, "Zoom")
        if pt is not None:
            out[0], out[1] = float(pt.get("x", out[0])), float(pt.get("y", out[1]))
        if z is not None:
            out[2] = float(z.get("x", out[2]))
        lx, hx, ly, hy = self.ptz_limits
        if clamp and not (lx <= out[0] <= hx and ly <= out[1] <= hy and 0 <= out[2] <= 1):
            raise invalid_arg("ter:InvalidPosition", "position out of range")
        return out

    def _pos_xml(self, p, tag="tt:Position"):
        return (f'<{tag}><tt:PanTilt x="{p[0]:.4f}" y="{p[1]:.4f}" space="{PTZ_SPACES}PanTiltSpaces/'
                f'PositionGenericSpace"/><tt:Zoom x="{p[2]:.4f}" space="{PTZ_SPACES}ZoomSpaces/PositionGenericSpace"/>'
                f"</{tag}>")

    @op("ptz", "GetNodes")
    def ptz_get_nodes(self, ctx, req):
        def space(tag, kind, name, x, y=None):
            yr = rng("YRange", *y) if y else ""
            return f"<tt:{tag}><tt:URI>{PTZ_SPACES}{kind}/{name}</tt:URI>{rng('XRange', *x)}{yr}</tt:{tag}>"
        spaces = (space("AbsolutePanTiltPositionSpace", "PanTiltSpaces", "PositionGenericSpace", (-1, 1), (-1, 1))
                  + space("AbsoluteZoomPositionSpace", "ZoomSpaces", "PositionGenericSpace", (0, 1))
                  + space("RelativePanTiltTranslationSpace", "PanTiltSpaces", "TranslationGenericSpace", (-1, 1),
                          (-1, 1))
                  + space("RelativeZoomTranslationSpace", "ZoomSpaces", "TranslationGenericSpace", (-1, 1))
                  + space("ContinuousPanTiltVelocitySpace", "PanTiltSpaces", "VelocityGenericSpace", (-1, 1), (-1, 1))
                  + space("ContinuousZoomVelocitySpace", "ZoomSpaces", "VelocityGenericSpace", (-1, 1))
                  + f"<tt:PanTiltSpeedSpace><tt:URI>{PTZ_SPACES}PanTiltSpaces/GenericSpeedSpace</tt:URI>"
                  f"{rng('XRange', 0, 1)}</tt:PanTiltSpeedSpace>"
                  + f"<tt:ZoomSpeedSpace><tt:URI>{PTZ_SPACES}ZoomSpaces/ZoomGenericSpeedSpace</tt:URI>"
                  f"{rng('XRange', 0, 1)}</tt:ZoomSpeedSpace>")
        return (f'<tptz:GetNodesResponse><tptz:PTZNode token="PTZNode_1" FixedHomePosition="false">'
                f"<tt:Name>PTZNode_1</tt:Name><tt:SupportedPTZSpaces>{spaces}</tt:SupportedPTZSpaces>"
                f"<tt:MaximumNumberOfPresets>128</tt:MaximumNumberOfPresets><tt:HomeSupported>true</tt:HomeSupported>"
                f"</tptz:PTZNode></tptz:GetNodesResponse>")

    @op("ptz", "GetConfigurations")
    def ptz_get_configurations(self, ctx, req):
        return (f"<tptz:GetConfigurationsResponse>{self.ptz_conf_xml('tptz:PTZConfiguration')}"
                f"</tptz:GetConfigurationsResponse>")

    @op("ptz", "GetConfiguration")
    def ptz_get_configuration(self, ctx, req):
        if text(req, "PTZConfigurationToken", default=text(req, "ConfigurationToken", default="")) != PTZ_CONFIG:
            raise invalid_arg("ter:NoConfig", "no ptz configuration")
        return (f"<tptz:GetConfigurationResponse>{self.ptz_conf_xml('tptz:PTZConfiguration')}"
                f"</tptz:GetConfigurationResponse>")

    @op("ptz", "SetConfiguration")
    def ptz_set_configuration(self, ctx, req):
        """PanTiltLimits(일반 위치 공간 −1~1 또는 도 단위 SphericalPositionSpaceDegrees ±180 · ±90, 최소 ≤ 최대)만 반영한다 —
        나머지 설정은 그대로. 이 카메라의 기계 범위는 ±180° · ±90° 라 도는 /180 · /90 으로 일반 공간에 옮긴다."""
        conf = child(req, "PTZConfiguration")
        if conf is None or conf.get("token") != PTZ_CONFIG:
            raise invalid_arg("ter:NoConfig", "no ptz configuration")
        r = child(conf, "PanTiltLimits", "Range")
        if r is not None:
            try:
                got = [float(text(r, axis, edge)) for axis in ("XRange", "YRange") for edge in ("Min", "Max")]
            except (TypeError, ValueError):
                raise invalid_arg("ter:ConfigModify", "bad PanTiltLimits")
            if (text(r, "URI") or "").endswith("SphericalPositionSpaceDegrees"):
                got = [got[0] / 180, got[1] / 180, got[2] / 90, got[3] / 90]
            if not (-1 <= got[0] <= got[1] <= 1 and -1 <= got[2] <= got[3] <= 1):
                raise invalid_arg("ter:ConfigModify", "PanTiltLimits out of space")
            self.ptz_limits = got
        return "<tptz:SetConfigurationResponse/>"

    @op("ptz", "GetConfigurationOptions")
    def ptz_get_configuration_options(self, ctx, req):
        gen = PTZ_SPACES
        return (f"<tptz:GetConfigurationOptionsResponse><tptz:PTZConfigurationOptions><tt:Spaces>"
                f"<tt:AbsolutePanTiltPositionSpace><tt:URI>{gen}PanTiltSpaces/PositionGenericSpace</tt:URI>"
                f"{rng('XRange', -1, 1)}{rng('YRange', -1, 1)}</tt:AbsolutePanTiltPositionSpace>"
                f"<tt:AbsolutePanTiltPositionSpace><tt:URI>{gen}PanTiltSpaces/SphericalPositionSpaceDegrees</tt:URI>"
                f"{rng('XRange', -180, 180)}{rng('YRange', -90, 90)}</tt:AbsolutePanTiltPositionSpace></tt:Spaces>"
                f"<tt:PTZTimeout><tt:Min>PT1S</tt:Min><tt:Max>PT60S</tt:Max></tt:PTZTimeout>"
                f"</tptz:PTZConfigurationOptions></tptz:GetConfigurationOptionsResponse>")

    @op("ptz", "GetStatus")
    def ptz_get_status(self, ctx, req):
        self._ptz_profile(req)
        moving = lambda i: "MOVING" if self.ptz_vel[i] else "IDLE"  # noqa: E731
        pt = "MOVING" if self.ptz_vel[0] or self.ptz_vel[1] else "IDLE"
        return (f"<tptz:GetStatusResponse><tptz:PTZStatus>{self._pos_xml(self.ptz_pos)}<tt:MoveStatus><tt:PanTilt>{pt}"
                f"</tt:PanTilt><tt:Zoom>{moving(2)}</tt:Zoom></tt:MoveStatus><tt:UtcTime>{iso(self.now())}</tt:UtcTime>"
                f"</tptz:PTZStatus></tptz:GetStatusResponse>")

    @op("ptz", "ContinuousMove")
    def ptz_continuous_move(self, ctx, req):
        self._ptz_profile(req)
        v = self._vector(child(req, "Velocity"), [0.0, 0.0, 0.0], clamp=False)
        timeout = text(req, "Timeout")
        self.ptz_vel = [max(-1.0, min(1.0, x)) for x in v]
        self.ptz_until = time.time() + (parse_duration(timeout) if timeout else 10)
        return "<tptz:ContinuousMoveResponse/>"

    @op("ptz", "AbsoluteMove")
    def ptz_absolute_move(self, ctx, req):
        self._ptz_profile(req)
        self.ptz_pos = self._vector(child(req, "Position"), self.ptz_pos, clamp=True)
        self.ptz_vel, self.ptz_until = [0.0, 0.0, 0.0], 0.0
        return "<tptz:AbsoluteMoveResponse/>"

    @op("ptz", "RelativeMove")
    def ptz_relative_move(self, ctx, req):
        self._ptz_profile(req)
        d = self._vector(child(req, "Translation"), [0.0, 0.0, 0.0], clamp=False)
        self.ptz_pos = [min(1.0, max(-1.0, self.ptz_pos[0] + d[0])), min(1.0, max(-1.0, self.ptz_pos[1] + d[1])),
                        min(1.0, max(0.0, self.ptz_pos[2] + d[2]))]
        self.ptz_vel, self.ptz_until = [0.0, 0.0, 0.0], 0.0
        return "<tptz:RelativeMoveResponse/>"

    @op("ptz", "Stop")
    def ptz_stop(self, ctx, req):
        self._ptz_profile(req)
        if text(req, "PanTilt", default="true") == "true":
            self.ptz_vel[0] = self.ptz_vel[1] = 0.0
        if text(req, "Zoom", default="true") == "true":
            self.ptz_vel[2] = 0.0
        return "<tptz:StopResponse/>"

    @op("ptz", "GetPresets")
    def ptz_get_presets(self, ctx, req):
        self._ptz_profile(req)
        items = "".join(f'<tptz:Preset token="{t}"><tt:Name>{esc(n)}</tt:Name>{self._pos_xml(p, "tt:PTZPosition")}'
                        f"</tptz:Preset>" for t, (n, p) in self.presets.items())
        return f"<tptz:GetPresetsResponse>{items}</tptz:GetPresetsResponse>"

    @op("ptz", "SetPreset")
    def ptz_set_preset(self, ctx, req):
        self._ptz_profile(req)
        tok = text(req, "PresetToken")
        if tok and tok not in self.presets:
            raise invalid_arg("ter:NoToken", f"no preset {tok}")
        if not tok and len(self.presets) >= 128:
            raise Fault("Receiver", ("ter:Action", "ter:TooManyPresets"), "too many presets")
        tok = tok or f"Preset_{next(self.preset_seq)}"
        self.presets[tok] = (text(req, "PresetName") or tok, list(self.ptz_pos))
        return f"<tptz:SetPresetResponse><tptz:PresetToken>{tok}</tptz:PresetToken></tptz:SetPresetResponse>"

    @op("ptz", "GotoPreset")
    def ptz_goto_preset(self, ctx, req):
        self._ptz_profile(req)
        tok = text(req, "PresetToken", default="")
        if tok not in self.presets:
            raise invalid_arg("ter:NoToken", f"no preset {tok}")
        self.ptz_pos = list(self.presets[tok][1])
        self.ptz_vel, self.ptz_until = [0.0, 0.0, 0.0], 0.0
        return "<tptz:GotoPresetResponse/>"

    @op("ptz", "RemovePreset")
    def ptz_remove_preset(self, ctx, req):
        self._ptz_profile(req)
        tok = text(req, "PresetToken", default="")
        if self.presets.pop(tok, None) is None:
            raise invalid_arg("ter:NoToken", f"no preset {tok}")
        return "<tptz:RemovePresetResponse/>"

    @op("ptz", "GotoHomePosition")
    def ptz_goto_home(self, ctx, req):
        self._ptz_profile(req)
        self.ptz_pos = [0.0, 0.0, 0.0]
        self.ptz_vel, self.ptz_until = [0.0, 0.0, 0.0], 0.0
        return "<tptz:GotoHomePositionResponse/>"

    @op("ptz", "GetServiceCapabilities")
    def ptz_caps(self, ctx, req):
        return f"<tptz:GetServiceCapabilitiesResponse>{self.service_caps('ptz')}</tptz:GetServiceCapabilitiesResponse>"

    # --- Imaging --------------------------------------------------------------------------------------------
    def _video_source(self, req):
        tok = text(req, "VideoSourceToken", default="")
        if tok != VIDEO_SOURCE:
            raise invalid_arg("ter:NoSource", f"no video source {tok}")

    @op("imaging", "GetImagingSettings")
    def imaging_get(self, ctx, req):
        self._video_source(req)
        i = self.imaging
        return (f"<timg:GetImagingSettingsResponse><timg:ImagingSettings><tt:BacklightCompensation><tt:Mode>"
                f"{i['BacklightCompensation']}</tt:Mode></tt:BacklightCompensation><tt:Brightness>{i['Brightness']:g}"
                f"</tt:Brightness><tt:ColorSaturation>{i['ColorSaturation']:g}</tt:ColorSaturation><tt:Contrast>"
                f"{i['Contrast']:g}</tt:Contrast><tt:IrCutFilter>{i['IrCutFilter']}</tt:IrCutFilter><tt:Sharpness>"
                f"{i['Sharpness']:g}</tt:Sharpness><tt:WideDynamicRange><tt:Mode>{i['WideDynamicRange']}</tt:Mode>"
                f"<tt:Level>{i['WdrLevel']:g}</tt:Level></tt:WideDynamicRange><tt:WhiteBalance><tt:Mode>"
                f"{i['WhiteBalance']}</tt:Mode></tt:WhiteBalance></timg:ImagingSettings>"
                f"</timg:GetImagingSettingsResponse>")

    @op("imaging", "SetImagingSettings")
    def imaging_set(self, ctx, req):
        self._video_source(req)
        s = child(req, "ImagingSettings")
        new = dict(self.imaging)
        for key in ("Brightness", "ColorSaturation", "Contrast", "Sharpness"):
            if num(s, key) is not None:
                new[key] = num(s, key)
        for key, path, allowed in (("BacklightCompensation", ("BacklightCompensation", "Mode"), ("ON", "OFF")),
                                   ("IrCutFilter", ("IrCutFilter",), ("ON", "OFF", "AUTO")),
                                   ("WideDynamicRange", ("WideDynamicRange", "Mode"), ("ON", "OFF")),
                                   ("WhiteBalance", ("WhiteBalance", "Mode"), ("AUTO", "MANUAL"))):
            v = text(s, *path)
            if v is not None:
                if v not in allowed:
                    raise invalid_arg("ter:SettingsInvalid", f"{key}={v}")
                new[key] = v
        if num(s, "WideDynamicRange", "Level") is not None:
            new["WdrLevel"] = num(s, "WideDynamicRange", "Level")
        if any(not 0 <= new[k] <= 100 for k in ("Brightness", "ColorSaturation", "Contrast", "Sharpness", "WdrLevel")):
            raise invalid_arg("ter:SettingsInvalid", "value out of range 0..100")
        self.imaging = new
        return "<timg:SetImagingSettingsResponse/>"

    @op("imaging", "GetOptions")
    def imaging_options(self, ctx, req):
        self._video_source(req)
        r = lambda k: rng(k, 0, 100)  # noqa: E731
        return (f"<timg:GetOptionsResponse><timg:ImagingOptions><tt:BacklightCompensation><tt:Mode>OFF</tt:Mode>"
                f"<tt:Mode>ON</tt:Mode></tt:BacklightCompensation>{r('Brightness')}{r('ColorSaturation')}"
                f"{r('Contrast')}<tt:IrCutFilterModes>ON</tt:IrCutFilterModes><tt:IrCutFilterModes>OFF"
                f"</tt:IrCutFilterModes><tt:IrCutFilterModes>AUTO</tt:IrCutFilterModes>{r('Sharpness')}"
                f"<tt:WideDynamicRange><tt:Mode>OFF</tt:Mode><tt:Mode>ON</tt:Mode>{r('Level')}</tt:WideDynamicRange>"
                f"<tt:WhiteBalance><tt:Mode>AUTO</tt:Mode><tt:Mode>MANUAL</tt:Mode></tt:WhiteBalance>"
                f"</timg:ImagingOptions></timg:GetOptionsResponse>")

    @op("imaging", "GetServiceCapabilities")
    def imaging_caps(self, ctx, req):
        return f"<timg:GetServiceCapabilitiesResponse>{self.service_caps('imaging')}</timg:GetServiceCapabilitiesResponse>"

    # --- Events ---------------------------------------------------------------------------------------------
    def _sources(self, short):
        if short == "DigitalInput":
            return tuple(self.inputs) or ("DigitalInput_1",)
        return (VIDEO_SOURCE,)

    def _source_items(self, short, src):
        names = [n for n, _ in TOPICS[short][1]]
        vals = {"Source": src, "InputToken": src, "VideoSourceConfigurationToken": VSC,
                "VideoAnalyticsConfigurationToken": "VideoAnalyticsConfig_1", "Rule": _RULES.get(short, "")}
        return "".join(f'<tt:SimpleItem Name="{n}" Value="{esc(vals[n])}"/>' for n in names)

    def _message(self, short, src, value, operation):
        topic, _, (dname, _), prop = TOPICS[short]
        op_attr = f' PropertyOperation="{operation}"' if prop else ""
        val = bool_text(value) if isinstance(value, bool) else value
        return topic, (f'<wsnt:Topic Dialect="{TOPIC_DIALECT}">{topic}</wsnt:Topic><wsnt:Message>'
                       f'<tt:Message UtcTime="{iso(self.now())}"{op_attr}><tt:Source>{self._source_items(short, src)}'
                       f'</tt:Source><tt:Data><tt:SimpleItem Name="{dname}" Value="{val}"/></tt:Data></tt:Message>'
                       f"</wsnt:Message>")

    def emit(self, short, value=None, source=None):
        """이벤트를 하나 발생시킨다(모든 구독의 큐에). 상태형 토픽은 현재 상태도 바꾼다."""
        with self.lock:
            if short not in self.topics:
                raise ValueError(f"{self.id} 는 토픽 {short} 를 지원하지 않는다(지원: {', '.join(self.topics)})")
            src = source or random.choice(self._sources(short))
            if TOPICS[short][3]:
                value = True if value is None else bool(value)
                self.ev_state[(short, src)] = value
            elif value is None:
                value = random.randint(1, 9999)
            topic, body = self._message(short, src, value, "Changed")
            for sub in self.subs.values():
                if sub.wants(topic):
                    sub.queue.append(body)
            self.cond.notify_all()
            return {"topic": topic, "source": src, "value": value}

    def _initialized(self, sub):
        for (short, src), value in self.ev_state.items():
            topic, body = self._message(short, src, value, "Initialized")
            if sub.wants(topic):
                sub.queue.append(body)

    def _sub(self, ctx, req):
        sid = ctx.path.rstrip("/").rsplit("/", 1)[-1]
        sub = self.subs.get(sid)
        if sub is None or sub.expires < time.time():
            self.subs.pop(sid, None)
            raise Fault("Sender", ("wsrf-rw:ResourceUnknownFault",), f"unknown subscription {sid}")
        return sub

    def _sub_xml(self, ctx, sub):
        return f"{ctx.url('events')}/sub/{sub.id}"

    @op("events", "GetEventProperties")
    def events_properties(self, ctx, req):
        tree = {}
        for short in self.topics:
            node = tree
            for part in TOPICS[short][0].split(":", 1)[1].split("/"):
                node = node.setdefault(part, {})
            node[None] = short

        def render(node):
            out = ""
            for name, sub in node.items():
                if name is None:
                    continue
                inner = render(sub)
                if None in sub:
                    _, src, (dname, dtype), prop = TOPICS[sub[None]]
                    items = "".join(f'<tt:SimpleItemDescription Name="{n}" Type="{t}"/>' for n, t in src)
                    inner += (f'<tt:MessageDescription IsProperty="{bool_text(prop)}"><tt:Source>{items}</tt:Source>'
                              f'<tt:Data><tt:SimpleItemDescription Name="{dname}" Type="{dtype}"/></tt:Data>'
                              f"</tt:MessageDescription>")
                    out += f'<tns1:{name} wstop:topic="true">{inner}</tns1:{name}>'
                else:
                    out += f"<tns1:{name}>{inner}</tns1:{name}>"
            return out
        return (f"<tev:GetEventPropertiesResponse><tev:TopicNamespaceLocation>"
                f"http://www.onvif.org/onvif/ver10/topics/topicns.xml</tev:TopicNamespaceLocation>"
                f"<wsnt:FixedTopicSet>true</wsnt:FixedTopicSet><wstop:TopicSet>{render(tree)}</wstop:TopicSet>"
                f"<wsnt:TopicExpressionDialect>{TOPIC_DIALECT}</wsnt:TopicExpressionDialect>"
                f"<wsnt:TopicExpressionDialect>http://docs.oasis-open.org/wsn/t-1/TopicExpression/Concrete"
                f"</wsnt:TopicExpressionDialect><tev:MessageContentFilterDialect>"
                f"http://www.onvif.org/ver10/tev/messageContentFilter/ItemFilter</tev:MessageContentFilterDialect>"
                f"<tev:MessageContentSchemaLocation>http://www.onvif.org/onvif/ver10/schema/onvif.xsd"
                f"</tev:MessageContentSchemaLocation></tev:GetEventPropertiesResponse>")

    def _termination(self, value, default):
        """InitialTerminationTime · TerminationTime: 기간(PT60S) 또는 카메라 시계 기준 절대 시각 → 남은 초."""
        if not value:
            return default
        try:
            return parse_duration(value) if value.strip().startswith("P") else parse_iso(value) - self.now()
        except ValueError:
            raise invalid_arg("ter:InvalidTerminationTime", f"invalid termination time {value}")

    @op("events", "CreatePullPointSubscription")
    def events_create(self, ctx, req):
        timeout = self._termination(text(req, "InitialTerminationTime"), 60)
        if timeout <= 0:
            raise invalid_arg("ter:InvalidTerminationTime", "termination time in the past")
        expr = text(req, "Filter", "TopicExpression")
        filters = [f.strip().removesuffix("//.").rstrip("/") for f in expr.split("|")] if expr else []
        sub = Subscription(str(next(self.sub_seq)), timeout, [f for f in filters if f])
        self.subs[sub.id] = sub
        # 실제 카메라처럼 구독하자마자 상태형 토픽의 현재 값을 Initialized 로 보낸다.
        self._initialized(sub)
        now = self.now()
        return (f"<tev:CreatePullPointSubscriptionResponse><tev:SubscriptionReference><wsa:Address>"
                f"{self._sub_xml(ctx, sub)}</wsa:Address></tev:SubscriptionReference><wsnt:CurrentTime>{iso(now)}"
                f"</wsnt:CurrentTime><wsnt:TerminationTime>{iso(now + timeout)}</wsnt:TerminationTime>"
                f"</tev:CreatePullPointSubscriptionResponse>")

    @op("events", "PullMessages")
    def events_pull(self, ctx, req):
        sub = self._sub(ctx, req)
        try:
            wait = min(parse_duration(text(req, "Timeout", default="PT10S")), 120)
        except ValueError:
            raise invalid_arg("ter:InvalidArgs", "invalid Timeout")
        limit = max(1, int(num(req, "MessageLimit", default=10)))
        # PullMessages 는 구독 유지(keep-alive)도 겸한다.
        sub.expires = max(sub.expires, time.time() + sub.timeout_s)
        self.cond.wait_for(lambda: sub.queue or sub.id not in self.subs, timeout=wait)
        msgs = [sub.queue.popleft() for _ in range(min(limit, len(sub.queue)))]
        if msgs:
            self.events_out_at = time.time()
        ref = self._sub_xml(ctx, sub)
        body = "".join(f"<wsnt:NotificationMessage><wsnt:SubscriptionReference><wsa:Address>{ref}</wsa:Address>"
                       f"</wsnt:SubscriptionReference>{m}</wsnt:NotificationMessage>" for m in msgs)
        now = self.now()
        return (f"<tev:PullMessagesResponse><tev:CurrentTime>{iso(now)}</tev:CurrentTime><tev:TerminationTime>"
                f"{iso(now + sub.expires - time.time())}</tev:TerminationTime>{body}</tev:PullMessagesResponse>")

    @op("events", "Renew", ns="wsnt")
    def events_renew(self, ctx, req):
        sub = self._sub(ctx, req)
        sub.timeout_s = self._termination(text(req, "TerminationTime"), sub.timeout_s)
        sub.expires = time.time() + sub.timeout_s
        now = self.now()
        return (f"<wsnt:RenewResponse><wsnt:TerminationTime>{iso(now + sub.timeout_s)}</wsnt:TerminationTime>"
                f"<wsnt:CurrentTime>{iso(now)}</wsnt:CurrentTime></wsnt:RenewResponse>")

    @op("events", "Unsubscribe", ns="wsnt")
    def events_unsubscribe(self, ctx, req):
        sub = self._sub(ctx, req)
        del self.subs[sub.id]
        self.cond.notify_all()
        return "<wsnt:UnsubscribeResponse/>"

    @op("events", "SetSynchronizationPoint")
    def events_sync(self, ctx, req):
        sub = self._sub(ctx, req)
        self._initialized(sub)
        self.cond.notify_all()
        return "<tev:SetSynchronizationPointResponse/>"

    @op("events", "GetServiceCapabilities")
    def events_caps(self, ctx, req):
        return f"<tev:GetServiceCapabilitiesResponse>{self.service_caps('events')}</tev:GetServiceCapabilitiesResponse>"

    def tick_events(self, now):
        """자동 이벤트: period_s 마다 probability 확률로 토픽 하나를 발생시키고, 상태형은 3초 뒤 false 로."""
        for item in [r for r in self.resets if r[0] <= now]:
            self.resets.remove(item)
            self.emit(item[1], False, item[2])
        if self.next_event is None or now < self.next_event or not self.topics:
            return
        self.next_event = now + self.event_period
        if random.random() < self.event_prob:
            e = self.emit(random.choice(self.topics))
            short = next(k for k, t in TOPICS.items() if t[0] == e["topic"])
            if TOPICS[short][3]:
                self.resets.append((now + 3, short, e["source"]))

    def reset_after_reboot(self):
        with self.lock:
            self.subs.clear()
            self.cond.notify_all()
            self.fail_count = 0
            self.locked_until = 0.0
            self.ptz_vel, self.ptz_until = [0.0, 0.0, 0.0], 0.0

    # --- DeviceIO -------------------------------------------------------------------------------------------
    @op("deviceio", "GetVideoSources")
    def io_video_sources(self, ctx, req):
        return f"<tmd:GetVideoSourcesResponse><tmd:Token>{VIDEO_SOURCE}</tmd:Token></tmd:GetVideoSourcesResponse>"

    @op("deviceio", "GetAudioSources")
    def io_audio_sources(self, ctx, req):
        tok = "<tmd:Token>AudioSource_1</tmd:Token>" if self.cfg.get("audio") else ""
        return f"<tmd:GetAudioSourcesResponse>{tok}</tmd:GetAudioSourcesResponse>"

    @op("deviceio", "GetDigitalInputs")
    def io_inputs(self, ctx, req):
        items = "".join(f'<tmd:DigitalInputs token="{t}" IdleState="closed"/>' for t in self.inputs)
        return f"<tmd:GetDigitalInputsResponse>{items}</tmd:GetDigitalInputsResponse>"

    @op("deviceio", "GetRelayOutputs")
    def io_relays(self, ctx, req):
        items = "".join(f'<tmd:RelayOutputs token="{t}"><tt:Properties><tt:Mode>Bistable</tt:Mode><tt:DelayTime>PT1S'
                        f"</tt:DelayTime><tt:IdleState>open</tt:IdleState></tt:Properties></tmd:RelayOutputs>"
                        for t in self.relays)
        return f"<tmd:GetRelayOutputsResponse>{items}</tmd:GetRelayOutputsResponse>"

    @op("deviceio", "SetRelayOutputState")
    def io_set_relay(self, ctx, req):
        tok, state = text(req, "RelayOutputToken", default=""), text(req, "LogicalState", default="")
        if tok not in self.relays:
            raise invalid_arg("ter:RelayToken", f"no relay output {tok}")
        if state not in ("active", "inactive"):
            raise invalid_arg("ter:InvalidArgs", f"invalid LogicalState {state}")
        self.relays[tok] = state
        self.sim.log(f"{self.id}: 릴레이 {tok} → {state}")
        return "<tmd:SetRelayOutputStateResponse/>"

    @op("deviceio", "GetServiceCapabilities")
    def io_caps(self, ctx, req):
        return f"<tmd:GetServiceCapabilitiesResponse>{self.service_caps('deviceio')}</tmd:GetServiceCapabilitiesResponse>"

    # --- Recording · Search · Replay(Profile G, 최소 구현) ---------------------------------------------------
    def _recording_span(self):
        """가짜 녹화 구간: 카메라 시계 기준 3일 전부터 지금까지."""
        now = self.now()
        return now - 3 * 86400, now

    def _source_xml(self, ctx):
        return (f"<tt:Source><tt:SourceId>{ctx.url('device')}</tt:SourceId><tt:Name>{esc(self.name)}</tt:Name>"
                f"<tt:Location>{esc(self.location)}</tt:Location><tt:Description>{esc(self.cfg.get('model', ''))}"
                f"</tt:Description><tt:Address>{ctx.url('device')}</tt:Address></tt:Source>")

    @op("recording", "GetRecordings")
    def rec_get_recordings(self, ctx, req):
        return (f"<trc:GetRecordingsResponse><trc:RecordingItem><tt:RecordingToken>{RECORDING}</tt:RecordingToken>"
                f"<tt:Configuration>{self._source_xml(ctx)}<tt:Content>edge recording</tt:Content>"
                f"<tt:MaximumRetentionTime>PT0S</tt:MaximumRetentionTime></tt:Configuration><tt:Tracks><tt:Track>"
                f"<tt:TrackToken>VIDEO001</tt:TrackToken><tt:Configuration><tt:TrackType>Video</tt:TrackType>"
                f"<tt:Description>main video</tt:Description></tt:Configuration></tt:Track></tt:Tracks>"
                f"</trc:RecordingItem></trc:GetRecordingsResponse>")

    @op("recording", "GetServiceCapabilities")
    def rec_caps(self, ctx, req):
        return f"<trc:GetServiceCapabilitiesResponse>{self.service_caps('recording')}</trc:GetServiceCapabilitiesResponse>"

    @op("search", "FindRecordings")
    def search_find(self, ctx, req):
        tok = f"Search_{next(self.search_seq)}"
        self.searches[tok] = time.time()
        return f"<tse:FindRecordingsResponse><tse:SearchToken>{tok}</tse:SearchToken></tse:FindRecordingsResponse>"

    @op("search", "GetRecordingSearchResults")
    def search_results(self, ctx, req):
        tok = text(req, "SearchToken", default="")
        if tok not in self.searches:
            raise invalid_arg("ter:InvalidToken", f"unknown search {tok}")
        first, last = self._recording_span()
        codec = self.main().conf["codec"].upper()
        return (f"<tse:GetRecordingSearchResultsResponse><tse:ResultList><tt:SearchState>Completed</tt:SearchState>"
                f"<tt:RecordingInformation><tt:RecordingToken>{RECORDING}</tt:RecordingToken>{self._source_xml(ctx)}"
                f"<tt:EarliestRecording>{iso(first)}</tt:EarliestRecording><tt:LatestRecording>{iso(last)}"
                f"</tt:LatestRecording><tt:Content>edge recording</tt:Content><tt:Track><tt:TrackToken>VIDEO001"
                f"</tt:TrackToken><tt:TrackType>Video</tt:TrackType><tt:Description>{codec}</tt:Description>"
                f"<tt:DataFrom>{iso(first)}</tt:DataFrom><tt:DataTo>{iso(last)}</tt:DataTo></tt:Track>"
                f"<tt:RecordingStatus>Recording</tt:RecordingStatus></tt:RecordingInformation></tse:ResultList>"
                f"</tse:GetRecordingSearchResultsResponse>")

    @op("search", "EndSearch")
    def search_end(self, ctx, req):
        tok = text(req, "SearchToken", default="")
        if self.searches.pop(tok, None) is None:
            raise invalid_arg("ter:InvalidToken", f"unknown search {tok}")
        return f"<tse:EndSearchResponse><tse:Endpoint>{iso(self.now())}</tse:Endpoint></tse:EndSearchResponse>"

    @op("search", "GetServiceCapabilities")
    def search_caps(self, ctx, req):
        return f"<tse:GetServiceCapabilitiesResponse>{self.service_caps('search')}</tse:GetServiceCapabilitiesResponse>"

    @op("replay", "GetReplayUri")
    def replay_uri(self, ctx, req):
        tok = text(req, "RecordingToken", default="")
        if tok != RECORDING:
            raise invalid_arg("ter:InvalidToken", f"unknown recording {tok}")
        # 재생은 반복 영상(메인 스트림 경로)으로 대신한다.
        return f"<trp:GetReplayUriResponse><trp:Uri>{self.stream_uri(ctx, self.main())}</trp:Uri></trp:GetReplayUriResponse>"

    @op("replay", "GetServiceCapabilities")
    def replay_caps(self, ctx, req):
        return f"<trp:GetServiceCapabilitiesResponse>{self.service_caps('replay')}</trp:GetServiceCapabilitiesResponse>"

    # --- 상태(제어 API) -------------------------------------------------------------------------------------
    def status(self):
        with self.lock:
            now = time.time()
            self._ptz_settle()
            return {
                "id": self.id, "name": self.name, "port": self.port, "up": self.up,
                "device_url": f"{'https' if self.https else 'http'}://{self.sim.advertise_host}:{self.port}"
                              "/onvif/device_service",
                "manufacturer": self.cfg.get("manufacturer"), "model": self.cfg.get("model"),
                "profiles": self.cfg.get("profiles", ["S"]), "services": self.services,
                "users": [u["username"] for u in self.users.values()],
                "clock_offset_s": round(self.clock_offset, 3),
                "auth": {"failures": self.fail_count, "locked_for_s": round(max(0.0, self.locked_until - now), 1),
                         "force_fail": self.force_auth_fail},
                "reboot_for_s": round(max(0.0, self.reboot_until - now), 1),
                "drop_for_s": round(max(0.0, self.drop_until - now), 1),
                "unstable": self.cfg.get("unstable"),
                "auto_events_s": float(self.event_period) if self.next_event is not None else None,
                "streams": [{"name": s.name, "path": s.path, "profile": s.profile, "encoder": s.encoder,
                             "configured": s.conf, "file": s.file(self.sim.media_dir, self.cfg).name,
                             "paused": s.name in self.paused} for s in self.streams],
                "ptz": {"position": [round(x, 4) for x in self.ptz_pos], "presets": list(self.presets)}
                if "ptz" in self.services else None,
                "relays": self.relays, "topics": self.topics, "subscriptions": len(self.subs),
                "events_pending": sum(len(s.queue) for s in self.subs.values()),
                "events_quiet_s": round(now - self.events_out_at, 1) if self.events_out_at else None,
            }


# --- HTTP 서버 ------------------------------------------------------------------------------------------------

class OnvifHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "SimCam/1.0"
    sys_version = ""

    def log_message(self, fmt, *args):
        pass

    def _host(self):
        h = self.headers.get("Host") or self.server.camera.sim.advertise_host
        return h[1:h.index("]")] if h.startswith("[") else h.rsplit(":", 1)[0] if h.count(":") == 1 else h

    def _send(self, status, headers, payload, ctype="application/soap+xml; charset=utf-8"):
        data = payload.encode() if isinstance(payload, str) else payload
        self.send_response(status)
        self.send_header("Content-Type", headers.pop("Content-Type", ctype))
        for k, v in headers.items():
            for one in (v if isinstance(v, list) else [v]):  # 같은 이름 헤더 여러 개(WWW-Authenticate)
                self.send_header(k, one)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        self._send(*self.server.camera.handle_soap(self.path, self.headers, body, self._host()))

    def do_GET(self):
        if self.path.startswith("/onvif/snapshot/"):
            self._send(*self.server.camera.handle_snapshot(self.path, self.headers))
        else:
            self._send(404, {}, b"", "text/plain")


class CameraServer(ThreadingHTTPServer):
    """카메라 HTTP 서버. 재부팅 흉내 때 듣기 소켓뿐 아니라 열린 연결도 모두 끊는다."""
    daemon_threads = True
    # Windows 의 SO_REUSEADDR 는 이미 쓰는 포트에도 bind 를 허락해 두 시뮬레이터가 같은 포트를 나눠 갖게 된다.
    allow_reuse_address = not hasattr(socket, "SO_EXCLUSIVEADDRUSE")

    def __init__(self, addr, camera, tls_context=None):
        self.camera = camera
        self.conns = set()
        self.tls_context = tls_context  # https 카메라 — 받은 연결마다 TLS 핸드셰이크(요청 스레드에서)
        super().__init__(addr, OnvifHandler)

    def finish_request(self, request, client_address):
        if self.tls_context is not None:
            try:
                request = self.tls_context.wrap_socket(request, server_side=True)
            except (OSError, ValueError):
                return
        super().finish_request(request, client_address)

    def process_request(self, request, client_address):
        self.conns.add(request)
        super().process_request(request, client_address)

    def handle_error(self, request, client_address):
        pass  # 클라이언트가 끊거나 재부팅 흉내로 연결을 끊을 때의 소켓 오류 — 시뮬레이터에는 정상

    def shutdown_request(self, request):
        self.conns.discard(request)
        super().shutdown_request(request)

    def stop(self):
        self.shutdown()
        self.server_close()
        for s in list(self.conns):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
