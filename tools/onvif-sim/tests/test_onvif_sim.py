"""ONVIF 시뮬레이터 통합 시험 — 작은 구성(카메라 2대 · 저해상도)으로 up 한 뒤 SOAP 서비스 · 인증 · 이벤트 · RTSP ·
고장 주입 · WS-Discovery · down 을 확인한다. mediamtx · ffmpeg 가 없으면 setup 이 실패해 시험이 실패한다(건너뛰지 않음).

  python -m unittest discover -s tools/onvif-sim/tests -v
"""
import base64
import copy
import hashlib
import json
import os
import re
import secrets
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import unittest.mock
import urllib.error
import urllib.request
import uuid
import xml.etree.ElementTree as ET
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
SIM_DIR = HERE.parent
sys.path.insert(0, str(SIM_DIR))
import portslot  # noqa: E402
import simmedia  # noqa: E402
from onvif_sim import http_json, pid_alive  # noqa: E402

# 포트는 고정하지 않는다: cameras_test.json 의 포트는 기준 포트에서의 오프셋이고, 시험은 portslot 의 빈 블록(50개)을
# 잠가 그 첫 포트를 --port-base 로 준다 — ctest 병렬 실행 · 같은 PC 의 다른 작업 트리 시험과 겹쳐도 부딪히지 않게.
CONFIG = HERE / "cameras_test.json"
OFFSETS = simmedia.load_config(CONFIG)  # 포트 값이 오프셋 그대로인 구성
CFG = copy.deepcopy(OFFSETS)  # setUpClass 가 블록 기준 포트를 더한다(T01 · T02 는 그 안의 카메라를 그대로 가리킨다)
T01, T02 = CFG["cameras"]
SIM = [sys.executable, str(SIM_DIR / "onvif_sim.py")]
ENV = {**os.environ, "PYTHONIOENCODING": "utf-8"}  # 자식 출력(한국어)을 콘솔 코드 페이지와 무관하게 읽는다

NS = {
    "s": "http://www.w3.org/2003/05/soap-envelope",
    "tt": "http://www.onvif.org/ver10/schema",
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
    "wsnt": "http://docs.oasis-open.org/wsn/b-2",
    "wsa": "http://www.w3.org/2005/08/addressing",
    "wstop": "http://docs.oasis-open.org/wsn/t-1",
    "tns1": "http://www.onvif.org/ver10/topics",
    "d": "http://schemas.xmlsoap.org/ws/2005/04/discovery",
    "a": "http://schemas.xmlsoap.org/ws/2004/08/addressing",
}
NS_DECL = " ".join(f'xmlns:{p}="{u}"' for p, u in NS.items())
WSSE = "http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd"
WSU = "http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd"
TOKEN_PROFILE = "http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-username-token-profile-1.0"


def iso_utc(t):
    return datetime.fromtimestamp(t, timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"


def md5(s):
    return hashlib.md5(s.encode()).hexdigest()


def http(url, data=None, headers=None, method=None):
    req = urllib.request.Request(url, data=data, headers=headers or {}, method=method)
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            return r.status, dict(r.headers), r.read()
    except urllib.error.HTTPError as e:
        return e.code, dict(e.headers), e.read()


def digest_header(challenge, user, password, method, uri):
    p = {k: a or b for k, a, b in re.findall(r'(\w+)=(?:"([^"]*)"|([^,\s]*))', challenge[7:])}
    cnonce, nc = secrets.token_hex(8), "00000001"
    ha1, ha2 = md5(f"{user}:{p['realm']}:{password}"), md5(f"{method}:{uri}")
    resp = md5(f"{ha1}:{p['nonce']}:{nc}:{cnonce}:auth:{ha2}")
    return (f'Digest username="{user}", realm="{p["realm"]}", nonce="{p["nonce"]}", uri="{uri}", algorithm=MD5, '
            f'qop=auth, nc={nc}, cnonce="{cnonce}", response="{resp}"')


def soap(cam, path, body, auth="wsse", user="admin", password=None, offset=0.0, text_pw=False):
    """auth = None | wsse | digest. 반환 (HTTP 상태, 헤더, 응답 루트)."""
    password = password if password is not None else cam["users"][0]["password"]
    header = ""
    if auth == "wsse":
        nonce, created = secrets.token_bytes(16), iso_utc(time.time() + offset)
        if text_pw:
            pw, kind = password, "#PasswordText"
        else:
            pw = base64.b64encode(hashlib.sha1(nonce + created.encode() + password.encode()).digest()).decode()
            kind = "#PasswordDigest"
        header = (f'<s:Header><wsse:Security xmlns:wsse="{WSSE}" xmlns:wsu="{WSU}" s:mustUnderstand="1">'
                  f"<wsse:UsernameToken><wsse:Username>{user}</wsse:Username><wsse:Password Type=\"{TOKEN_PROFILE}{kind}\">"
                  f"{pw}</wsse:Password><wsse:Nonce>{base64.b64encode(nonce).decode()}</wsse:Nonce>"
                  f"<wsu:Created>{created}</wsu:Created></wsse:UsernameToken></wsse:Security></s:Header>")
    env = f'<?xml version="1.0" encoding="UTF-8"?><s:Envelope {NS_DECL}>{header}<s:Body>{body}</s:Body></s:Envelope>'
    url = f"http://127.0.0.1:{cam['port']}{path}"
    hdrs = {"Content-Type": "application/soap+xml; charset=utf-8"}
    status, rh, data = http(url, env.encode(), hdrs)
    if auth == "digest" and status == 401:
        hdrs["Authorization"] = digest_header(rh["WWW-Authenticate"], user, password, "POST", path)
        status, rh, data = http(url, env.encode(), hdrs)
    return status, rh, ET.fromstring(data) if data else None


def fault_codes(root):
    return [v.text for v in root.iterfind(".//s:Fault/s:Code//s:Value", NS)]


def ctl(path, body=None):
    return http_json(f"http://127.0.0.1:{CFG['control_port']}{path}", body, timeout=30)


def take_block():
    """빈 포트 블록을 잠근다 → (기준 포트, 잠금). 시뮬레이터가 쓸 포트(RTCP 포함)가 모두 bind 되는 블록만 쓴다.
    NVR_PORT_BASE(check.ps1 이 잡은 슬롯)가 있으면 그 슬롯의 블록을 먼저 쓴다(계약 1)."""
    offs = [OFFSETS[k] for k in simmedia.PORT_KEYS] + [OFFSETS["rtp_port"] + 1] + [c["port"] for c in OFFSETS["cameras"]]
    prefer = portslot._aligned_slot(portslot.env_port_base())
    skip = set()
    while True:
        slot, block, base, lock = portslot.acquire_block(prefer, skip=skip)
        if all(portslot._bindable(base + o) for o in offs):
            return base, lock
        lock.close()  # 블록 잠금 밖의 프로그램이 쓰는 포트가 있다 — 다음 블록으로
        skip.add((slot, block))


def sim_cmd(command, base, *extra):
    return SIM + [command, "--config", str(CONFIG), "--port-base", str(base), *extra]


def wait_sim(proc, control_port, timeout=90):
    """준비 = 제어 API 가 응답하고 모든 카메라 HTTP · 스트림이 섰다. 마지막 상태(또는 None)를 돌려준다."""
    deadline = time.time() + timeout
    st = None
    while time.time() < deadline and proc.poll() is None:
        try:
            st = http_json(f"http://127.0.0.1:{control_port}/api/status", timeout=30)
            if st["ready"]:
                break
        except OSError:
            pass
        time.sleep(0.5)
    return st


def probe(port, types="dn:NetworkVideoTransmitter", scopes="", group=False):
    """WS-Discovery Probe 를 보내고 2초 동안 받은 응답 → [(RelatesTo, ProbeMatch)]. group=True 면 멀티캐스트 3702 로."""
    msg_id = f"uuid:{uuid.uuid4()}"
    sc = f"<d:Scopes>{scopes}</d:Scopes>" if scopes else ""
    body = (f'<?xml version="1.0" encoding="UTF-8"?><s:Envelope xmlns:s="{NS["s"]}" xmlns:a="{NS["a"]}" '
            f'xmlns:d="{NS["d"]}" xmlns:dn="http://www.onvif.org/ver10/network/wsdl" xmlns:tds="{NS["tds"]}">'
            f"<s:Header><a:MessageID>{msg_id}</a:MessageID><a:To>urn:schemas-xmlsoap-org:ws:2005:04:discovery"
            f"</a:To><a:Action>http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe</a:Action></s:Header>"
            f"<s:Body><d:Probe><d:Types>{types}</d:Types>{sc}</d:Probe></s:Body></s:Envelope>")
    out = []
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.settimeout(0.5)
        if group:
            s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, struct.pack("b", 1))
            s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_LOOP, 1)
        s.sendto(body.encode(), ("239.255.255.250", 3702) if group else ("127.0.0.1", port))
        deadline = time.time() + 2
        while time.time() < deadline:
            try:
                r = ET.fromstring(s.recvfrom(65536)[0])
            except (socket.timeout, ConnectionResetError):
                continue
            except ET.ParseError:  # 3702 의 다른 프로그램(Function Discovery 등) 응답
                continue
            out.append((r.findtext(".//a:RelatesTo", namespaces=NS), r.find(".//d:ProbeMatches/d:ProbeMatch", NS)))
    return msg_id, out


def xaddrs(matches):
    return sorted(m.findtext("d:XAddrs", namespaces=NS) for m in matches if m is not None)


def device_url(port):
    return f"http://127.0.0.1:{port}/onvif/device_service"


def cam_status(cam_id):
    return next(c for c in ctl("/api/status")["cameras"] if c["id"] == cam_id)


def rtsp_url(cam, stream, password=None):
    pw = password if password is not None else cam["users"][0]["password"]
    return f"rtsp://admin:{pw}@127.0.0.1:{CFG['rtsp_port']}/{cam['id']}/{stream}"


def ffprobe(url):
    r = subprocess.run([simmedia.tool("ffprobe"), "-v", "error", "-rw_timeout", "10000000", "-rtsp_transport", "tcp",
                        "-show_entries", "stream=codec_name,width,height", "-of", "json", url],
                       capture_output=True, text=True, timeout=60)
    return r.returncode, (json.loads(r.stdout)["streams"] if r.returncode == 0 else r.stderr)


def probe_until_ok(url, timeout=30):
    """송출을 다시 시작한 직후에는 mediamtx 가 잠시 404 를 줄 수 있어 성공할 때까지 몇 번 묻는다."""
    deadline = time.time() + timeout
    while True:
        code, streams = ffprobe(url)
        if code == 0 or time.time() > deadline:
            return code, streams
        time.sleep(0.5)


def wait_ready(timeout=60):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            if ctl("/api/status")["ready"]:
                return
        except OSError:
            pass
        time.sleep(0.5)
    raise AssertionError(f"{timeout}초 안에 준비되지 않았다")


class OnvifSimTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        r = subprocess.run(SIM + ["setup", "--config", str(CONFIG)], capture_output=True, text=True, encoding="utf-8",
                           errors="replace", env=ENV, timeout=1200)
        if r.returncode:
            raise AssertionError(f"setup 실패(mediamtx · ffmpeg 가 nvr-deps 에 있어야 한다):\n{r.stdout}\n{r.stderr}")
        cls.base, cls.block = take_block()  # 시험이 끝날 때까지 쥔다 — 그동안 이 블록의 포트는 다른 시험이 쓰지 않는다
        simmedia.apply_port_base(CFG, cls.base)
        cls.log = tempfile.TemporaryFile()
        cls.proc = subprocess.Popen(sim_cmd("up", cls.base), stdout=cls.log, stderr=subprocess.STDOUT, env=ENV)
        # Discovery 는 열지 못해도 시뮬레이터가 계속 돌므로 따로 본다.
        st = wait_sim(cls.proc, CFG["control_port"])
        if not (st and st["ready"] and st["discovery"]):
            out = cls.output()
            cls.tearDownClass()  # setUpClass 가 실패하면 tearDownClass 는 돌지 않는다
            raise AssertionError(f"시뮬레이터가 준비되지 않았다:\n{out}")

    @classmethod
    def output(cls):
        cls.log.seek(0)
        return cls.log.read().decode("utf-8", errors="replace")

    @staticmethod
    def stop_sim(proc, base, cfg):
        if proc.poll() is None:
            subprocess.run(sim_cmd("down", base), capture_output=True, env=ENV, timeout=60)
            try:
                proc.wait(30)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        # 실행 폴더(sim-media/run-<제어 포트>)는 블록마다 달라 쌓이므로 지운다.
        shutil.rmtree(simmedia.run_dir(cfg), ignore_errors=True)

    @classmethod
    def tearDownClass(cls):
        cls.stop_sim(cls.proc, cls.base, CFG)
        cls.log.close()
        cls.block.close()

    def setUp(self):
        wait_ready()

    # --- Device ---------------------------------------------------------------------------------------------
    def test_device_service(self):
        st, _, r = soap(T01, "/onvif/device_service", "<tds:GetSystemDateAndTime/>", auth=None)
        self.assertEqual(st, 200)
        self.assertEqual(r.tag, f"{{{NS['s']}}}Envelope")
        self.assertIsNotNone(r.find(".//tds:SystemDateAndTime/tt:UTCDateTime/tt:Date/tt:Year", NS))

        st, _, r = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>")
        self.assertEqual(st, 200)
        info = r.find(".//tds:GetDeviceInformationResponse", NS)
        self.assertEqual(info.findtext("tds:Manufacturer", namespaces=NS), T01["manufacturer"])
        self.assertEqual(info.findtext("tds:SerialNumber", namespaces=NS), T01["serial"])
        self.assertEqual(info.findtext("tds:FirmwareVersion", namespaces=NS), T01["firmware"])

        _, _, r = soap(T01, "/onvif/device_service", "<tds:GetNetworkInterfaces/>")
        self.assertEqual(r.findtext(".//tds:NetworkInterfaces/tt:Info/tt:HwAddress", namespaces=NS), T01["mac"])
        _, _, r = soap(T01, "/onvif/device_service", "<tds:GetHostname/>")
        self.assertTrue(r.findtext(".//tds:HostnameInformation/tt:Name", namespaces=NS))
        _, _, r = soap(T01, "/onvif/device_service", "<tds:GetUsers/>")
        self.assertEqual(r.findtext(".//tds:User/tt:Username", namespaces=NS), "admin")

        _, _, r = soap(T01, "/onvif/device_service", "<tds:GetScopes/>")
        scopes = [s.text for s in r.iterfind(".//tds:Scopes/tt:ScopeItem", NS)]
        for want in ("onvif://www.onvif.org/name/Test%20PTZ", "onvif://www.onvif.org/location/test/lab/bench-1",
                     "onvif://www.onvif.org/Profile/Streaming", "onvif://www.onvif.org/Profile/G",
                     "onvif://www.onvif.org/hardware/HB-T100"):
            self.assertIn(want, scopes)
        st, _, _ = soap(T01, "/onvif/device_service", "<tds:SetScopes><tds:Scopes>onvif://www.onvif.org/location/"
                                                      "test/lab/moved</tds:Scopes></tds:SetScopes>")
        self.assertEqual(st, 200)
        _, _, r = soap(T01, "/onvif/device_service", "<tds:GetScopes/>")
        self.assertIn("onvif://www.onvif.org/location/test/lab/moved", [s.text for s in r.iterfind(".//tt:ScopeItem", NS)])
        soap(T01, "/onvif/device_service", "<tds:SetScopes><tds:Scopes>onvif://www.onvif.org/location/"
                                           f"{T01['location']}</tds:Scopes></tds:SetScopes>")

        _, _, r = soap(T01, "/onvif/device_service", "<tds:GetNTP/>")
        self.assertEqual(r.findtext(".//tds:NTPInformation/tt:NTPManual/tt:IPv4Address", namespaces=NS), "192.168.0.1")
        soap(T01, "/onvif/device_service", "<tds:SetNTP><tds:FromDHCP>false</tds:FromDHCP><tds:NTPManual>"
                                           "<tt:Type>DNS</tt:Type><tt:DNSname>ntp.example</tt:DNSname></tds:NTPManual>"
                                           "</tds:SetNTP>")
        _, _, r = soap(T01, "/onvif/device_service", "<tds:GetNTP/>")
        self.assertEqual(r.findtext(".//tt:NTPManual/tt:DNSname", namespaces=NS), "ntp.example")

    def test_services_and_capabilities(self):
        _, _, r = soap(T01, "/onvif/device_service",
                       "<tds:GetServices><tds:IncludeCapability>true</tds:IncludeCapability></tds:GetServices>")
        services = {s.findtext("tds:Namespace", namespaces=NS): s for s in r.iterfind(".//tds:Service", NS)}
        for p in ("tds", "trt", "tr2", "tptz", "timg", "tev", "tmd", "trc", "tse", "trp"):
            self.assertIn(NS[p], services)
        media = services[NS["trt"]]
        self.assertEqual(media.findtext("tds:XAddr", namespaces=NS), f"http://127.0.0.1:{T01['port']}/onvif/media_service")
        self.assertIsNotNone(media.find("tds:Capabilities/trt:Capabilities", NS))
        self.assertEqual(media.findtext("tds:Version/tt:Major", namespaces=NS), "2")

        _, _, r = soap(T02, "/onvif/device_service", "<tds:GetServices><tds:IncludeCapability>false"
                                                     "</tds:IncludeCapability></tds:GetServices>", offset=420)
        self.assertEqual({s.text for s in r.iterfind(".//tds:Service/tds:Namespace", NS)}, {NS["tds"], NS["trt"]})

        _, _, r = soap(T01, "/onvif/device_service", "<tds:GetCapabilities><tds:Category>All</tds:Category>"
                                                     "</tds:GetCapabilities>")
        caps = r.find(".//tds:Capabilities", NS)
        for path in ("tt:Device/tt:XAddr", "tt:Media/tt:XAddr", "tt:PTZ/tt:XAddr", "tt:Events/tt:XAddr",
                     "tt:Imaging/tt:XAddr", "tt:Extension/tt:DeviceIO/tt:XAddr", "tt:Extension/tt:Recording/tt:XAddr"):
            self.assertTrue(caps.findtext(path, namespaces=NS), path)
        _, _, r = soap(T01, "/onvif/device_service", "<tds:GetServiceCapabilities/>")
        self.assertIsNotNone(r.find(".//tds:GetServiceCapabilitiesResponse/tds:Capabilities/tds:Security", NS))

    # --- Media ----------------------------------------------------------------------------------------------
    def test_media1(self):
        _, _, r = soap(T01, "/onvif/media_service", "<trt:GetProfiles/>")
        profiles = r.findall(".//trt:Profiles", NS)
        self.assertEqual([p.get("token") for p in profiles], ["Profile_main", "Profile_sub", "Profile_third"])
        main = profiles[0].find("tt:VideoEncoderConfiguration", NS)
        self.assertEqual(main.findtext("tt:Encoding", namespaces=NS), "H264")
        self.assertEqual(main.findtext("tt:Resolution/tt:Width", namespaces=NS), "640")
        self.assertEqual(main.findtext("tt:H264/tt:GovLength", namespaces=NS), "15")
        self.assertIsNotNone(profiles[0].find("tt:PTZConfiguration", NS))
        for p, stream in zip(profiles, ("main", "sub", "third")):
            _, _, u = soap(T01, "/onvif/media_service", "<trt:GetStreamUri><trt:StreamSetup><tt:Stream>RTP-Unicast"
                                                        "</tt:Stream><tt:Transport><tt:Protocol>RTSP</tt:Protocol>"
                                                        "</tt:Transport></trt:StreamSetup><trt:ProfileToken>"
                                                        f"{p.get('token')}</trt:ProfileToken></trt:GetStreamUri>")
            self.assertEqual(u.findtext(".//trt:MediaUri/tt:Uri", namespaces=NS),
                             f"rtsp://127.0.0.1:{CFG['rtsp_port']}/t01/{stream}")
        _, _, r = soap(T01, "/onvif/media_service", "<trt:GetProfile><trt:ProfileToken>Profile_sub</trt:ProfileToken>"
                                                    "</trt:GetProfile>")
        self.assertEqual(r.find(".//trt:Profile", NS).get("token"), "Profile_sub")
        st, _, r = soap(T01, "/onvif/media_service", "<trt:GetProfile><trt:ProfileToken>nope</trt:ProfileToken>"
                                                     "</trt:GetProfile>")
        self.assertEqual(st, 400)
        self.assertIn("ter:NoProfile", fault_codes(r))

        # 스냅샷: Digest 인증 뒤 JPEG
        _, _, r = soap(T01, "/onvif/media_service", "<trt:GetSnapshotUri><trt:ProfileToken>Profile_main"
                                                    "</trt:ProfileToken></trt:GetSnapshotUri>")
        snap = r.findtext(".//trt:MediaUri/tt:Uri", namespaces=NS)
        st, h, _ = http(snap)
        self.assertEqual(st, 401)
        path = snap.split(str(T01["port"]), 1)[1]
        st, h, data = http(snap, headers={"Authorization": digest_header(h["WWW-Authenticate"], "admin",
                                                                         T01["users"][0]["password"], "GET", path)})
        self.assertEqual((st, h["Content-Type"], data[:2]), (200, "image/jpeg", b"\xff\xd8"))

        _, _, r = soap(T01, "/onvif/media_service", "<trt:GetVideoSources/>")
        self.assertEqual(r.find(".//trt:VideoSources", NS).get("token"), "VideoSource_1")
        _, _, r = soap(T01, "/onvif/media_service", "<trt:GetAudioSources/>")
        self.assertEqual(len(r.findall(".//trt:AudioSources", NS)), 1)
        _, _, r = soap(T02, "/onvif/media_service", "<trt:GetAudioSources/>", offset=420)
        self.assertEqual(len(r.findall(".//trt:AudioSources", NS)), 0)
        _, _, r = soap(T01, "/onvif/media_service", "<trt:GetVideoEncoderConfigurations/>")
        self.assertEqual(len(r.findall(".//trt:Configurations", NS)), 3)
        _, _, r = soap(T01, "/onvif/media_service", "<trt:GetVideoEncoderConfiguration><trt:ConfigurationToken>"
                                                    "VideoEncoder_sub</trt:ConfigurationToken>"
                                                    "</trt:GetVideoEncoderConfiguration>")
        self.assertEqual(r.findtext(".//trt:Configuration/tt:Resolution/tt:Width", namespaces=NS), "320")
        _, _, r = soap(T01, "/onvif/media_service", "<trt:GetVideoEncoderConfigurationOptions><trt:ProfileToken>"
                                                    "Profile_main</trt:ProfileToken>"
                                                    "</trt:GetVideoEncoderConfigurationOptions>")
        opts = r.find(".//trt:Options/tt:H264", NS)
        self.assertEqual(opts.findtext("tt:ResolutionsAvailable/tt:Width", namespaces=NS), "640")
        self.assertEqual(opts.findtext("tt:GovLengthRange/tt:Max", namespaces=NS), "60")

    def test_media2(self):
        _, _, r = soap(T01, "/onvif/media2_service", "<tr2:GetProfiles><tr2:Type>All</tr2:Type></tr2:GetProfiles>")
        profiles = r.findall(".//tr2:Profiles", NS)
        self.assertEqual(len(profiles), 3)
        enc = profiles[0].find("tr2:Configurations/tr2:VideoEncoder", NS)
        self.assertEqual((enc.get("GovLength"), enc.findtext("tt:Encoding", namespaces=NS)), ("15", "H264"))
        self.assertEqual(enc.findtext("tt:RateControl/tt:BitrateLimit", namespaces=NS), "384")
        self.assertIsNotNone(profiles[0].find("tr2:Configurations/tr2:PTZ", NS))
        _, _, r = soap(T01, "/onvif/media2_service", "<tr2:GetStreamUri><tr2:Protocol>RTSP</tr2:Protocol>"
                                                     "<tr2:ProfileToken>Profile_third</tr2:ProfileToken></tr2:GetStreamUri>")
        self.assertEqual(r.findtext(".//tr2:Uri", namespaces=NS), f"rtsp://127.0.0.1:{CFG['rtsp_port']}/t01/third")
        _, _, r = soap(T01, "/onvif/media2_service", "<tr2:GetSnapshotUri><tr2:ProfileToken>Profile_sub"
                                                     "</tr2:ProfileToken></tr2:GetSnapshotUri>")
        self.assertTrue(r.findtext(".//tr2:Uri", namespaces=NS).endswith("/onvif/snapshot/Profile_sub.jpg"))
        _, _, r = soap(T01, "/onvif/media2_service", "<tr2:GetVideoEncoderConfigurations><tr2:ProfileToken>Profile_sub"
                                                     "</tr2:ProfileToken></tr2:GetVideoEncoderConfigurations>")
        self.assertEqual([c.get("token") for c in r.findall(".//tr2:Configurations", NS)], ["VideoEncoder_sub"])
        _, _, r = soap(T01, "/onvif/media2_service", "<tr2:GetVideoEncoderConfigurationOptions><tr2:ProfileToken>"
                                                     "Profile_main</tr2:ProfileToken>"
                                                     "</tr2:GetVideoEncoderConfigurationOptions>")
        self.assertEqual(r.find(".//tr2:Options", NS).get("GovLengthRange"), "1 60")

    def test_set_video_encoder_switches_media(self):
        def set_vec(gov, width=640, height=360):
            return soap(T01, "/onvif/media_service",
                        f'<trt:SetVideoEncoderConfiguration><trt:Configuration token="VideoEncoder_main">'
                        f"<tt:Name>VideoEncoder_main</tt:Name><tt:UseCount>1</tt:UseCount><tt:Encoding>H264</tt:Encoding>"
                        f"<tt:Resolution><tt:Width>{width}</tt:Width><tt:Height>{height}</tt:Height></tt:Resolution>"
                        f"<tt:Quality>5</tt:Quality><tt:RateControl><tt:FrameRateLimit>15</tt:FrameRateLimit>"
                        f"<tt:EncodingInterval>1</tt:EncodingInterval><tt:BitrateLimit>500</tt:BitrateLimit>"
                        f"</tt:RateControl><tt:H264><tt:GovLength>{gov}</tt:GovLength><tt:H264Profile>Main"
                        f"</tt:H264Profile></tt:H264></trt:Configuration><trt:ForcePersistence>true"
                        f"</trt:ForcePersistence></trt:SetVideoEncoderConfiguration>")
        st, _, _ = set_vec(30)
        self.assertEqual(st, 200)
        _, _, r = soap(T01, "/onvif/media_service", "<trt:GetVideoEncoderConfiguration><trt:ConfigurationToken>"
                                                    "VideoEncoder_main</trt:ConfigurationToken>"
                                                    "</trt:GetVideoEncoderConfiguration>")
        self.assertEqual(r.findtext(".//tt:H264/tt:GovLength", namespaces=NS), "30")
        self.assertEqual(r.findtext(".//tt:RateControl/tt:BitrateLimit", namespaces=NS), "500")
        main = cam_status("t01")["streams"][0]
        self.assertIn("_g30_", main["file"])  # GOP 2초로 미리 만든 영상으로 바꿔 끼웠다
        code, streams = probe_until_ok(rtsp_url(T01, "main"))
        self.assertEqual(code, 0, streams)

        st, _, r = set_vec(30, 1920, 1080)
        self.assertEqual(st, 400)
        self.assertIn("ter:ConfigModify", fault_codes(r))
        # 제어 API 로 GOP 1초 · 비트레이트를 되돌린다
        res = ctl("/api/cameras/t01/encoder", {"stream": "main", "gop_s": 1, "kbps": 384})
        self.assertIn("_g15_", res["camera"]["streams"][0]["file"])
        self.assertEqual(res["camera"]["streams"][0]["configured"]["gov"], 15)

    # --- PTZ · Imaging · IO · Profile G ----------------------------------------------------------------------
    def test_ptz(self):
        p = "/onvif/ptz_service"
        tok = "<tptz:ProfileToken>Profile_main</tptz:ProfileToken>"

        def pos():
            _, _, r = soap(T01, p, f"<tptz:GetStatus>{tok}</tptz:GetStatus>")
            pt, z = r.find(".//tptz:PTZStatus/tt:Position/tt:PanTilt", NS), r.find(".//tt:Position/tt:Zoom", NS)
            return (float(pt.get("x")), float(pt.get("y")), float(z.get("x")),
                    r.findtext(".//tt:MoveStatus/tt:PanTilt", namespaces=NS))

        _, _, r = soap(T01, p, "<tptz:GetNodes/>")
        self.assertEqual(r.find(".//tptz:PTZNode", NS).get("token"), "PTZNode_1")
        self.assertEqual(r.findtext(".//tt:HomeSupported", namespaces=NS), "true")
        _, _, r = soap(T01, p, "<tptz:GetConfigurations/>")
        self.assertEqual(r.findtext(".//tptz:PTZConfiguration/tt:NodeToken", namespaces=NS), "PTZNode_1")

        soap(T01, p, f'<tptz:AbsoluteMove>{tok}<tptz:Position><tt:PanTilt x="0.5" y="-0.25"/><tt:Zoom x="0.3"/>'
                     f"</tptz:Position></tptz:AbsoluteMove>")
        self.assertEqual(pos(), (0.5, -0.25, 0.3, "IDLE"))
        soap(T01, p, f'<tptz:RelativeMove>{tok}<tptz:Translation><tt:PanTilt x="0.1" y="0"/></tptz:Translation>'
                     f"</tptz:RelativeMove>")
        self.assertAlmostEqual(pos()[0], 0.6)
        _, _, r = soap(T01, p, f"<tptz:SetPreset>{tok}<tptz:PresetName>door</tptz:PresetName></tptz:SetPreset>")
        preset = r.findtext(".//tptz:PresetToken", namespaces=NS)
        soap(T01, p, f"<tptz:GotoHomePosition>{tok}</tptz:GotoHomePosition>")
        self.assertEqual(pos()[:3], (0.0, 0.0, 0.0))
        _, _, r = soap(T01, p, f"<tptz:GetPresets>{tok}</tptz:GetPresets>")
        self.assertEqual(r.findtext(f".//tptz:Preset[@token='{preset}']/tt:Name", namespaces=NS), "door")
        soap(T01, p, f"<tptz:GotoPreset>{tok}<tptz:PresetToken>{preset}</tptz:PresetToken></tptz:GotoPreset>")
        self.assertAlmostEqual(pos()[0], 0.6)
        soap(T01, p, f"<tptz:RemovePreset>{tok}<tptz:PresetToken>{preset}</tptz:PresetToken></tptz:RemovePreset>")
        st, _, r = soap(T01, p, f"<tptz:GotoPreset>{tok}<tptz:PresetToken>{preset}</tptz:PresetToken></tptz:GotoPreset>")
        self.assertEqual(st, 400)
        self.assertIn("ter:NoToken", fault_codes(r))

        soap(T01, p, f"<tptz:GotoHomePosition>{tok}</tptz:GotoHomePosition>")
        soap(T01, p, f'<tptz:ContinuousMove>{tok}<tptz:Velocity><tt:PanTilt x="1" y="0"/></tptz:Velocity>'
                     f"</tptz:ContinuousMove>")
        time.sleep(0.6)
        x, _, _, moving = pos()
        self.assertGreater(x, 0.05)
        self.assertEqual(moving, "MOVING")
        soap(T01, p, f"<tptz:Stop>{tok}<tptz:PanTilt>true</tptz:PanTilt><tptz:Zoom>true</tptz:Zoom></tptz:Stop>")
        x1 = pos()
        time.sleep(0.3)
        self.assertEqual(pos(), x1)
        self.assertEqual(x1[3], "IDLE")

    def test_ptz_config_presets(self):
        """설정의 presets 는 시작 때부터 있다 — 촬영 · e2e 가 SetPreset 없이 「이미 있는 프리셋으로 이동」 만 하게(U-064)."""
        p = "/onvif/ptz_service"
        tok = "<tptz:ProfileToken>Profile_main</tptz:ProfileToken>"
        self.assertIn("Preset_Gate", cam_status("t01")["ptz"]["presets"])
        _, _, r = soap(T01, p, f"<tptz:GetPresets>{tok}</tptz:GetPresets>")
        self.assertEqual(r.findtext(".//tptz:Preset[@token='Preset_Gate']/tt:Name", namespaces=NS), "정문 진입로")
        soap(T01, p, f"<tptz:GotoHomePosition>{tok}</tptz:GotoHomePosition>")
        soap(T01, p, f"<tptz:GotoPreset>{tok}<tptz:PresetToken>Preset_Gate</tptz:PresetToken></tptz:GotoPreset>")
        self.assertEqual(cam_status("t01")["ptz"]["position"], [0.4, 0.15, 0.3])
        soap(T01, p, f"<tptz:GotoHomePosition>{tok}</tptz:GotoHomePosition>")

    def test_ptz_limits(self):
        """S22 P3b — SetConfiguration 의 PanTiltLimits(일반 공간)를 받아 GetConfiguration(s) 에 보이고, 이동이 그 안에 머문다.
        GetConfigurationOptions 는 내려보낼 수 있는 공간 범위(−1~1)를 알린다. 끝에 원래(−1~1)로 되돌린다."""
        p = "/onvif/ptz_service"
        tok = "<tptz:ProfileToken>Profile_main</tptz:ProfileToken>"
        conf = "<tptz:ConfigurationToken>PTZConfig_1</tptz:ConfigurationToken>"

        def limits(lo_x, hi_x, lo_y, hi_y, space="PositionGenericSpace"):
            gen = f"http://www.onvif.org/ver10/tptz/PanTiltSpaces/{space}"
            return (f'<tptz:SetConfiguration><tptz:PTZConfiguration token="PTZConfig_1"><tt:Name>PTZConfig_1</tt:Name>'
                    f"<tt:UseCount>1</tt:UseCount><tt:NodeToken>PTZNode_1</tt:NodeToken><tt:PanTiltLimits><tt:Range>"
                    f"<tt:URI>{gen}</tt:URI><tt:XRange><tt:Min>{lo_x}</tt:Min><tt:Max>{hi_x}</tt:Max></tt:XRange>"
                    f"<tt:YRange><tt:Min>{lo_y}</tt:Min><tt:Max>{hi_y}</tt:Max></tt:YRange></tt:Range></tt:PanTiltLimits>"
                    f"</tptz:PTZConfiguration><tptz:ForcePersistence>true</tptz:ForcePersistence></tptz:SetConfiguration>")

        _, _, r = soap(T01, p, f"<tptz:GetConfigurationOptions>{conf}</tptz:GetConfigurationOptions>")
        self.assertEqual(r.findtext(".//tt:AbsolutePanTiltPositionSpace/tt:XRange/tt:Min", namespaces=NS), "-1")
        try:
            st, _, _ = soap(T01, p, limits(-0.5, 0.5, -0.25, 0.25))
            self.assertEqual(st, 200)
            _, _, r = soap(T01, p, f"<tptz:GetConfiguration>{conf}</tptz:GetConfiguration>")
            self.assertEqual(r.findtext(".//tt:PanTiltLimits/tt:Range/tt:XRange/tt:Max", namespaces=NS), "0.5")
            self.assertEqual(r.findtext(".//tt:PanTiltLimits/tt:Range/tt:YRange/tt:Min", namespaces=NS), "-0.25")
            # 범위 밖 절대 이동은 거절, 연속 이동은 경계에서 멈춘다
            st, _, r = soap(T01, p, f'<tptz:AbsoluteMove>{tok}<tptz:Position><tt:PanTilt x="0.9" y="0"/></tptz:Position>'
                                    f"</tptz:AbsoluteMove>")
            self.assertEqual(st, 400)
            soap(T01, p, f"<tptz:GotoHomePosition>{tok}</tptz:GotoHomePosition>")
            soap(T01, p, f'<tptz:ContinuousMove>{tok}<tptz:Velocity><tt:PanTilt x="1" y="1"/></tptz:Velocity>'
                         f"<tptz:Timeout>PT2S</tptz:Timeout></tptz:ContinuousMove>")
            time.sleep(1.5)
            _, _, r = soap(T01, p, f"<tptz:GetStatus>{tok}</tptz:GetStatus>")
            pt = r.find(".//tptz:PTZStatus/tt:Position/tt:PanTilt", NS)
            self.assertLessEqual(float(pt.get("x")), 0.5)
            self.assertLessEqual(float(pt.get("y")), 0.25)
            # 도 단위 공간(서버가 쓰는 것 — GetConfigurationOptions 가 알린다)은 /180 · /90 으로 옮긴다
            _, _, r = soap(T01, p, f"<tptz:GetConfigurationOptions>{conf}</tptz:GetConfigurationOptions>")
            self.assertIn("SphericalPositionSpaceDegrees", ET.tostring(r, encoding="unicode"))
            st, _, _ = soap(T01, p, limits(-90, 90, -45, 45, "SphericalPositionSpaceDegrees"))
            self.assertEqual(st, 200)
            _, _, r = soap(T01, p, f"<tptz:GetConfiguration>{conf}</tptz:GetConfiguration>")
            self.assertEqual(r.findtext(".//tt:PanTiltLimits/tt:Range/tt:XRange/tt:Min", namespaces=NS), "-0.5")
            # 틀린 범위(최소 > 최대 · 공간 밖)는 Fault
            for bad in (limits(0.5, -0.5, -1, 1), limits(-2, 1, -1, 1)):
                st, _, r = soap(T01, p, bad)
                self.assertEqual(st, 400)
        finally:
            soap(T01, p, f"<tptz:Stop>{tok}</tptz:Stop>")
            soap(T01, p, limits(-1, 1, -1, 1))
            soap(T01, p, f"<tptz:GotoHomePosition>{tok}</tptz:GotoHomePosition>")

    def test_imaging(self):
        p, src = "/onvif/imaging_service", "<timg:VideoSourceToken>VideoSource_1</timg:VideoSourceToken>"
        _, _, r = soap(T01, p, f"<timg:GetOptions>{src}</timg:GetOptions>")
        self.assertEqual(r.findtext(".//timg:ImagingOptions/tt:Brightness/tt:Max", namespaces=NS), "100")
        st, _, _ = soap(T01, p, f"<timg:SetImagingSettings>{src}<timg:ImagingSettings><tt:Brightness>70</tt:Brightness>"
                                f"<tt:IrCutFilter>OFF</tt:IrCutFilter></timg:ImagingSettings></timg:SetImagingSettings>")
        self.assertEqual(st, 200)
        _, _, r = soap(T01, p, f"<timg:GetImagingSettings>{src}</timg:GetImagingSettings>")
        self.assertEqual(r.findtext(".//timg:ImagingSettings/tt:Brightness", namespaces=NS), "70")
        self.assertEqual(r.findtext(".//timg:ImagingSettings/tt:IrCutFilter", namespaces=NS), "OFF")
        st, _, r = soap(T01, p, f"<timg:SetImagingSettings>{src}<timg:ImagingSettings><tt:Brightness>150"
                                f"</tt:Brightness></timg:ImagingSettings></timg:SetImagingSettings>")
        self.assertEqual(st, 400)
        self.assertIn("ter:SettingsInvalid", fault_codes(r))
        st, _, r = soap(T01, p, "<timg:GetOptions><timg:VideoSourceToken>x</timg:VideoSourceToken></timg:GetOptions>")
        self.assertIn("ter:NoSource", fault_codes(r))

    def test_deviceio(self):
        p = "/onvif/deviceio_service"
        _, _, r = soap(T01, p, "<tmd:GetDigitalInputs/>")
        self.assertEqual([i.get("token") for i in r.findall(".//tmd:DigitalInputs", NS)],
                         ["DigitalInput_1", "DigitalInput_2"])
        _, _, r = soap(T01, p, "<tmd:GetRelayOutputs/>")
        self.assertEqual(r.find(".//tmd:RelayOutputs", NS).get("token"), "RelayOutput_1")
        _, _, r = soap(T01, p, "<tmd:GetVideoSources/>")
        self.assertEqual(r.findtext(".//tmd:Token", namespaces=NS), "VideoSource_1")
        st, _, _ = soap(T01, p, "<tmd:SetRelayOutputState><tmd:RelayOutputToken>RelayOutput_1</tmd:RelayOutputToken>"
                                "<tmd:LogicalState>active</tmd:LogicalState></tmd:SetRelayOutputState>")
        self.assertEqual(st, 200)
        self.assertEqual(cam_status("t01")["relays"]["RelayOutput_1"], "active")
        st, _, r = soap(T01, p, "<tmd:SetRelayOutputState><tmd:RelayOutputToken>x</tmd:RelayOutputToken>"
                                "<tmd:LogicalState>active</tmd:LogicalState></tmd:SetRelayOutputState>")
        self.assertEqual(st, 400)

    def test_profile_g(self):
        _, _, r = soap(T01, "/onvif/recording_service", "<trc:GetRecordings/>")
        rec = r.findtext(".//trc:RecordingItem/tt:RecordingToken", namespaces=NS)
        self.assertEqual(rec, "Recording_1")
        _, _, r = soap(T01, "/onvif/search_service", "<tse:FindRecordings><tse:Scope/><tse:KeepAliveTime>PT10S"
                                                     "</tse:KeepAliveTime></tse:FindRecordings>")
        token = r.findtext(".//tse:SearchToken", namespaces=NS)
        _, _, r = soap(T01, "/onvif/search_service", f"<tse:GetRecordingSearchResults><tse:SearchToken>{token}"
                                                     f"</tse:SearchToken><tse:WaitTime>PT1S</tse:WaitTime>"
                                                     f"</tse:GetRecordingSearchResults>")
        info = r.find(".//tse:ResultList/tt:RecordingInformation", NS)
        self.assertEqual(r.findtext(".//tse:ResultList/tt:SearchState", namespaces=NS), "Completed")
        self.assertLess(info.findtext("tt:EarliestRecording", namespaces=NS),
                        info.findtext("tt:LatestRecording", namespaces=NS))
        soap(T01, "/onvif/search_service", f"<tse:EndSearch><tse:SearchToken>{token}</tse:SearchToken></tse:EndSearch>")
        _, _, r = soap(T01, "/onvif/replay_service", "<trp:GetReplayUri><trp:StreamSetup><tt:Stream>RTP-Unicast"
                                                     "</tt:Stream><tt:Transport><tt:Protocol>RTSP</tt:Protocol>"
                                                     "</tt:Transport></trp:StreamSetup><trp:RecordingToken>Recording_1"
                                                     "</trp:RecordingToken></trp:GetReplayUri>")
        self.assertEqual(r.findtext(".//trp:Uri", namespaces=NS), f"rtsp://127.0.0.1:{CFG['rtsp_port']}/t01/main")

    def test_unsupported_action_fault(self):
        for path, body in (("/onvif/ptz_service", "<tptz:GetNodes/>"),
                           ("/onvif/media2_service", "<tr2:GetProfiles/>"),
                           ("/onvif/event_service", "<tev:GetEventProperties/>"),
                           ("/onvif/device_service", "<tds:GetDNS/>")):
            st, _, r = soap(T02, path, body, offset=420)
            self.assertEqual(st, 500, body)
            self.assertEqual(fault_codes(r), ["s:Receiver", "ter:ActionNotSupported"], body)
            self.assertEqual(r.find(".//s:Fault/s:Reason/s:Text", NS).get("{http://www.w3.org/XML/1998/namespace}lang"),
                             "en")

    # --- 인증 -----------------------------------------------------------------------------------------------
    def test_auth_http_digest(self):
        st, h, _ = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>", auth=None)
        self.assertEqual(st, 401)
        self.assertTrue(h["WWW-Authenticate"].startswith("Digest "))
        self.assertIn('qop="auth"', h["WWW-Authenticate"])
        st, _, r = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>", auth="digest")
        self.assertEqual(st, 200)
        st, _, _ = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>", auth="digest", password="bad")
        self.assertEqual(st, 401)
        # 시계가 7분 틀린 카메라도 Digest 는 시각과 무관하다
        st, _, _ = soap(T02, "/onvif/device_service", "<tds:GetDeviceInformation/>", auth="digest")
        self.assertEqual(st, 200)

    def test_auth_username_token(self):
        st, _, _ = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>")
        self.assertEqual(st, 200)
        st, _, _ = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>", text_pw=True)
        self.assertEqual(st, 200)
        st, _, r = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>", password="bad")
        self.assertEqual(st, 400)
        self.assertEqual(fault_codes(r), ["s:Sender", "ter:NotAuthorized"])
        st, _, r = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>", user="nobody")
        self.assertIn("ter:NotAuthorized", fault_codes(r))
        st, _, _ = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>")
        self.assertEqual(st, 200)

    def test_auth_clock_skew(self):
        _, _, r = soap(T02, "/onvif/device_service", "<tds:GetSystemDateAndTime/>", auth=None)
        utc = r.find(".//tt:UTCDateTime", NS)
        cam = datetime(*(int(utc.findtext(f"tt:Date/tt:{k}", namespaces=NS)) for k in ("Year", "Month", "Day")),
                       *(int(utc.findtext(f"tt:Time/tt:{k}", namespaces=NS)) for k in ("Hour", "Minute", "Second")),
                       tzinfo=timezone.utc).timestamp()
        self.assertAlmostEqual(cam - time.time(), 420, delta=5)
        st, _, r = soap(T02, "/onvif/device_service", "<tds:GetDeviceInformation/>")  # 내 시계(7분 느림)
        self.assertEqual(st, 400)
        self.assertIn("ter:NotAuthorized", fault_codes(r))
        st, _, _ = soap(T02, "/onvif/device_service", "<tds:GetDeviceInformation/>", offset=cam - time.time())
        self.assertEqual(st, 200)

    def test_auth_lockout(self):
        for _ in range(5):
            st, _, _ = soap(T02, "/onvif/device_service", "<tds:GetDeviceInformation/>", password="bad", offset=420)
            self.assertEqual(st, 400)
        st, _, r = soap(T02, "/onvif/device_service", "<tds:GetDeviceInformation/>", offset=420)
        self.assertEqual(st, 400, "잠긴 동안에는 맞는 비밀번호도 거절한다")
        self.assertIn("locked", r.findtext(".//s:Reason/s:Text", namespaces=NS))
        self.assertGreater(cam_status("t02")["auth"]["locked_for_s"], 0)
        st, _, _ = soap(T02, "/onvif/device_service", "<tds:GetDeviceInformation/>", auth="digest")
        self.assertEqual(st, 401)
        time.sleep(CFG["lockout"]["seconds"] + 0.5)
        st, _, _ = soap(T02, "/onvif/device_service", "<tds:GetDeviceInformation/>", offset=420)
        self.assertEqual(st, 200)

    def test_control_clock_and_auth_fail(self):
        ctl("/api/cameras/t01/clock", {"offset_s": 3600})
        try:
            st, _, _ = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>")
            self.assertEqual(st, 400)
            st, _, _ = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>", offset=3600)
            self.assertEqual(st, 200)
        finally:
            ctl("/api/cameras/t01/clock", {"offset_s": 0})
        # SetSystemDateAndTime(Manual) 은 카메라 시계를 바꾼다
        t = datetime.fromtimestamp(time.time() - 7200, timezone.utc)
        st, _, _ = soap(T01, "/onvif/device_service",
                        f"<tds:SetSystemDateAndTime><tds:DateTimeType>Manual</tds:DateTimeType><tds:DaylightSavings>"
                        f"false</tds:DaylightSavings><tds:UTCDateTime><tt:Date><tt:Year>{t.year}</tt:Year><tt:Month>"
                        f"{t.month}</tt:Month><tt:Day>{t.day}</tt:Day></tt:Date><tt:Time><tt:Hour>{t.hour}</tt:Hour>"
                        f"<tt:Minute>{t.minute}</tt:Minute><tt:Second>{t.second}</tt:Second></tt:Time>"
                        f"</tds:UTCDateTime></tds:SetSystemDateAndTime>")
        self.assertEqual(st, 200)
        self.assertAlmostEqual(cam_status("t01")["clock_offset_s"], -7200, delta=5)
        st, _, _ = soap(T01, "/onvif/device_service", "<tds:SetSystemDateAndTime><tds:DateTimeType>NTP"
                                                      "</tds:DateTimeType><tds:DaylightSavings>false"
                                                      "</tds:DaylightSavings></tds:SetSystemDateAndTime>", offset=-7200)
        self.assertEqual(st, 200)
        self.assertEqual(cam_status("t01")["clock_offset_s"], 0)

        ctl("/api/cameras/t01/auth-fail", {"enabled": True})
        try:
            st, _, _ = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>")
            self.assertEqual(st, 400)
        finally:
            ctl("/api/cameras/t01/auth-fail", {"enabled": False, "unlock": True})
        st, _, _ = soap(T01, "/onvif/device_service", "<tds:GetDeviceInformation/>")
        self.assertEqual(st, 200)

    # --- 이벤트 ---------------------------------------------------------------------------------------------
    def _pull(self, address, timeout="PT1S", limit=100):
        path = address.split(str(T01["port"]), 1)[1]
        st, _, r = soap(T01, path, f"<tev:PullMessages><tev:Timeout>{timeout}</tev:Timeout><tev:MessageLimit>{limit}"
                                   f"</tev:MessageLimit></tev:PullMessages>")
        return st, r

    @staticmethod
    def _messages(r):
        out = []
        for m in r.iterfind(".//wsnt:NotificationMessage", NS):
            msg = m.find("wsnt:Message/tt:Message", NS)
            data = msg.find("tt:Data/tt:SimpleItem", NS)
            out.append((m.findtext("wsnt:Topic", namespaces=NS), msg.get("PropertyOperation"), data.get("Name"),
                        data.get("Value")))
        return out

    def _subscribe(self, expr=None):
        flt = (f'<tev:Filter><wsnt:TopicExpression Dialect="http://www.onvif.org/ver10/tev/topicExpression/'
               f'ConcreteSet">{expr}</wsnt:TopicExpression></tev:Filter>') if expr else ""
        st, _, r = soap(T01, "/onvif/event_service", f"<tev:CreatePullPointSubscription>{flt}"
                                                     f"<tev:InitialTerminationTime>PT60S</tev:InitialTerminationTime>"
                                                     f"</tev:CreatePullPointSubscription>")
        self.assertEqual(st, 200)
        self.assertTrue(r.findtext(".//wsnt:TerminationTime", namespaces=NS))
        return r.findtext(".//tev:SubscriptionReference/wsa:Address", namespaces=NS)

    def test_events_pullpoint(self):
        _, _, r = soap(T01, "/onvif/event_service", "<tev:GetEventProperties/>")
        topics = r.find(".//wstop:TopicSet", NS)
        motion = topics.find("tns1:VideoSource/tns1:MotionAlarm", NS)
        self.assertEqual(motion.get(f"{{{NS['wstop']}}}topic"), "true")
        self.assertEqual(motion.find("tt:MessageDescription", NS).get("IsProperty"), "true")
        for path in ("tns1:RuleEngine/tns1:CellMotionDetector/tns1:Motion",
                     "tns1:RuleEngine/tns1:FieldDetector/tns1:ObjectsInside",
                     "tns1:RuleEngine/tns1:LineDetector/tns1:Crossed",
                     "tns1:VideoSource/tns1:GlobalSceneChange/tns1:ImagingService",
                     "tns1:Device/tns1:Trigger/tns1:DigitalInput"):
            self.assertIsNotNone(topics.find(path, NS), path)

        addr = self._subscribe()
        _, r = self._pull(addr)
        init = self._messages(r)
        self.assertIn(("tns1:VideoSource/MotionAlarm", "Initialized", "State", "false"), init)

        # 롱 폴링: 기다리는 도중 제어 API 로 발생시킨 이벤트를 바로 받는다
        threading.Timer(1.0, ctl, ("/api/cameras/t01/event", {"topic": "MotionAlarm", "state": True})).start()
        t0 = time.time()
        st, r = self._pull(addr, "PT20S")
        self.assertEqual(st, 200)
        self.assertLess(time.time() - t0, 10)
        self.assertEqual(self._messages(r), [("tns1:VideoSource/MotionAlarm", "Changed", "State", "true")])
        self.assertEqual(r.find(".//tt:Message/tt:Source/tt:SimpleItem", NS).get("Value"), "VideoSource_1")

        t0 = time.time()
        _, r = self._pull(addr, "PT1S")
        self.assertEqual(self._messages(r), [])
        self.assertGreater(time.time() - t0, 0.8)

        ctl("/api/cameras/t01/event", {"topic": "tns1:RuleEngine/LineDetector/Crossed"})
        ctl("/api/cameras/t01/event", {"topic": "MotionAlarm", "state": False})
        _, r = self._pull(addr, "PT5S", limit=1)
        self.assertEqual(len(self._messages(r)), 1)  # MessageLimit
        _, r = self._pull(addr, "PT5S")
        self.assertEqual(self._messages(r), [("tns1:VideoSource/MotionAlarm", "Changed", "State", "false")])

        path = addr.split(str(T01["port"]), 1)[1]
        soap(T01, path, "<tev:SetSynchronizationPoint/>")
        _, r = self._pull(addr)
        self.assertTrue(all(m[1] == "Initialized" for m in self._messages(r)) and self._messages(r))

        st, _, r = soap(T01, path, "<wsnt:Renew><wsnt:TerminationTime>PT120S</wsnt:TerminationTime></wsnt:Renew>")
        self.assertEqual(st, 200)
        self.assertTrue(r.findtext(".//wsnt:RenewResponse/wsnt:TerminationTime", namespaces=NS))
        st, _, _ = soap(T01, path, "<wsnt:Unsubscribe/>")
        self.assertEqual(st, 200)
        st, r = self._pull(addr)
        self.assertEqual(st, 400)
        self.assertIn("wsrf-rw:ResourceUnknownFault", fault_codes(r))

    def test_events_pending_and_quiet_status(self):
        # e2e 데모가 「구독 뒤 이벤트가 잠잠해졌다」 를 재는 값: 아직 안 보낸 메시지 수 · 마지막으로 보낸 뒤 지난 초
        addr = self._subscribe()
        self.assertGreaterEqual(cam_status("t01")["events_pending"], 1)  # 구독하자마자 Initialized 가 쌓인다
        _, r = self._pull(addr)
        self.assertTrue(self._messages(r))
        st = cam_status("t01")
        self.assertEqual(st["events_pending"], 0)
        self.assertIsNotNone(st["events_quiet_s"])
        self.assertLess(st["events_quiet_s"], 5)
        path = addr.split(str(T01["port"]), 1)[1]
        soap(T01, path, "<wsnt:Unsubscribe/>")

    def test_events_topic_filter(self):
        addr = self._subscribe("tns1:Device/Trigger/DigitalInput")
        _, r = self._pull(addr)
        self.assertEqual({m[0] for m in self._messages(r)}, {"tns1:Device/Trigger/DigitalInput"})
        ctl("/api/cameras/t01/event", {"topic": "MotionAlarm", "state": True})
        ctl("/api/cameras/t01/event", {"topic": "DigitalInput", "state": True, "source": "DigitalInput_2"})
        _, r = self._pull(addr, "PT5S")
        self.assertEqual(self._messages(r), [("tns1:Device/Trigger/DigitalInput", "Changed", "LogicalState", "true")])
        self.assertEqual(r.find(".//tt:Source/tt:SimpleItem", NS).get("Value"), "DigitalInput_2")
        ctl("/api/cameras/t01/event", {"topic": "MotionAlarm", "state": False})
        ctl("/api/cameras/t01/event", {"topic": "DigitalInput", "state": False, "source": "DigitalInput_2"})
        soap(T01, addr.split(str(T01["port"]), 1)[1], "<wsnt:Unsubscribe/>")

    # --- RTSP · 고장 주입 -----------------------------------------------------------------------------------
    def test_rtsp_describe(self):
        for cam in (T01, T02):
            for s in cam["streams"]:
                code, streams = ffprobe(rtsp_url(cam, s["name"]))
                self.assertEqual(code, 0, streams)
                self.assertEqual((streams[0]["codec_name"], streams[0]["width"], streams[0]["height"]),
                                 ({"h264": "h264", "h265": "hevc"}[s["codec"]], s["width"], s["height"]))
        code, _ = ffprobe(rtsp_url(T01, "main", "wrong"))
        self.assertNotEqual(code, 0)
        code, _ = ffprobe(rtsp_url(T02, "main", T01["users"][0]["password"]))  # 다른 카메라 비밀번호
        self.assertNotEqual(code, 0)

    def test_rtsp_drop_fault(self):
        reader = subprocess.Popen([simmedia.tool("ffmpeg"), "-hide_banner", "-loglevel", "error", "-nostdin",
                                   "-rtsp_transport", "tcp", "-i", rtsp_url(T01, "sub"), "-c", "copy", "-f", "null", "-"],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            deadline = time.time() + 20
            while cam_status("t01")["streams"][1]["readers"] == 0 and time.time() < deadline:
                time.sleep(0.3)
            self.assertEqual(cam_status("t01")["streams"][1]["readers"], 1)
            ctl("/api/cameras/t01/rtp-drop", {"seconds": 6})
            reader.wait(15)  # 송출이 끊기면 읽던 RTSP 세션도 끊긴다
            code, _ = ffprobe(rtsp_url(T01, "sub"))
            self.assertNotEqual(code, 0, "끊긴 동안 DESCRIBE 는 실패해야 한다")
        finally:
            if reader.poll() is None:
                reader.kill()
        wait_ready()
        code, streams = ffprobe(rtsp_url(T01, "sub"))
        self.assertEqual(code, 0, streams)

    def test_pause_resume(self):
        ctl("/api/cameras/t01/pause", {"stream": "third"})
        deadline = time.time() + 10
        while cam_status("t01")["streams"][2]["ready"] and time.time() < deadline:
            time.sleep(0.3)
        st = cam_status("t01")["streams"]
        self.assertEqual([s["ready"] for s in st], [True, True, False])
        ctl("/api/cameras/t01/resume", {"stream": "third"})
        wait_ready()

    def test_unstable_on_off(self):
        # 시나리오가 불안정 카메라의 주기 끊김을 끄고 켠다(s2-sb8-rotation 이 cam09 경보로 순환이 멈추지 않게)
        ctl("/api/cameras/t01/unstable", {"every_s": 600, "down_s": 1})
        self.assertEqual(cam_status("t01")["unstable"], {"every_s": 600.0, "down_s": 1.0})
        ctl("/api/cameras/t01/unstable", {})
        self.assertIsNone(cam_status("t01")["unstable"])

    def test_auto_events_on_off(self):
        # 시나리오가 자동 이벤트를 끈다(s2-sb8-rotation — 이벤트가 오면 순환이 멈추는 것은 이 시나리오 밖)
        ctl("/api/cameras/t01/auto-events", {"period_s": 30})
        self.assertEqual(cam_status("t01")["auto_events_s"], 30.0)
        ctl("/api/cameras/t01/auto-events", {})
        self.assertIsNone(cam_status("t01")["auto_events_s"])

    def test_reboot(self):
        st, _, r = soap(T02, "/onvif/device_service", "<tds:SystemReboot/>", offset=420)
        self.assertEqual(st, 200)
        self.assertIn("Rebooting", r.findtext(".//tds:Message", namespaces=NS))
        deadline = time.time() + 5
        down = False
        while time.time() < deadline and not down:
            try:
                socket.create_connection(("127.0.0.1", T02["port"]), timeout=1).close()
                time.sleep(0.1)
            except OSError:
                down = True
        self.assertTrue(down, "재부팅 중에는 HTTP 가 닫혀야 한다")
        self.assertGreater(cam_status("t02")["reboot_for_s"], 0)
        code, _ = ffprobe(rtsp_url(T02, "sub"))
        self.assertNotEqual(code, 0)
        wait_ready()
        st, _, _ = soap(T02, "/onvif/device_service", "<tds:GetSystemDateAndTime/>", auth=None)
        self.assertEqual(st, 200)
        code, streams = ffprobe(rtsp_url(T02, "main"))
        self.assertEqual(code, 0, streams)

    # --- WS-Discovery ---------------------------------------------------------------------------------------
    def _probe(self, types="dn:NetworkVideoTransmitter", scopes="", port=None):
        msg_id, out = probe(port or CFG["discovery_port"], types, scopes)
        for relates_to, _ in out:
            self.assertEqual(relates_to, msg_id)
        return [m for _, m in out]

    def test_discovery_unicast(self):
        self.assertEqual(ctl("/api/status")["discovery_port"], self.base + OFFSETS["discovery_port"])
        matches = self._probe()
        self.assertEqual(len(matches), 2)
        by_port = {m.findtext("d:XAddrs", namespaces=NS): m for m in matches}
        self.assertEqual(set(by_port), {device_url(c["port"]) for c in (T01, T02)})
        m = by_port[device_url(T01["port"])]
        self.assertEqual(m.findtext("d:Types", namespaces=NS), "dn:NetworkVideoTransmitter tds:Device")
        scopes = m.findtext("d:Scopes", namespaces=NS).split()
        self.assertIn("onvif://www.onvif.org/name/Test%20PTZ", scopes)
        self.assertIn("onvif://www.onvif.org/location/test/lab/bench-1", scopes)
        self.assertTrue(m.findtext("a:EndpointReference/a:Address", namespaces=NS).startswith("urn:uuid:"))

        self.assertEqual(len(self._probe("tds:Device")), 2)
        g = self._probe(scopes="onvif://www.onvif.org/Profile/G")
        self.assertEqual(xaddrs(g), [device_url(T01["port"])])
        self.assertEqual(self._probe("dn:Printer"), [])

    def test_discovery_no_multicast_by_default(self):
        # 기본(--multicast 없음)은 239.255.255.250:3702 에 가입하지 않는다 — 같은 PC 의 다른 시뮬레이터 · 시험이 보낸
        # 멀티캐스트 Probe 에 답하지 않는다.
        self.assertFalse(ctl("/api/status")["discovery_multicast"])
        try:
            _, out = probe(0, group=True)
        except OSError:  # 멀티캐스트 경로가 없는 환경 — 가입하지 않았다는 상태 값만 본다
            return
        ours = {device_url(c["port"]) for c in (T01, T02)}
        self.assertEqual([x for x in xaddrs(m for _, m in out) if x in ours], [])

    def test_discovery_two_sims_isolated(self):
        # 다른 블록 기준으로 두 번째 시뮬레이터(카메라 1대)를 함께 띄우면 각자 자기 Probe 에만 답한다.
        base2, block2 = take_block()
        cfg2 = simmedia.apply_port_base(copy.deepcopy(OFFSETS), base2)
        cfg2["cameras"] = cfg2["cameras"][:1]
        with tempfile.TemporaryFile() as log2:
            proc2 = subprocess.Popen(sim_cmd("up", base2, "--cameras", "1"), stdout=log2, stderr=subprocess.STDOUT,
                                     env=ENV)
            try:
                st = wait_sim(proc2, cfg2["control_port"])
                log2.seek(0)
                self.assertTrue(st and st["ready"] and st["discovery"], log2.read().decode("utf-8", errors="replace"))
                self.assertEqual(xaddrs(self._probe()), sorted(device_url(c["port"]) for c in (T01, T02)))
                self.assertEqual(xaddrs(self._probe(port=cfg2["discovery_port"])), [device_url(cfg2["cameras"][0]["port"])])
            finally:
                self.stop_sim(proc2, base2, cfg2)
                block2.close()

    def test_status_needs_port_base(self):
        # 슬롯을 스스로 잡는 것은 up 뿐 — status · down 은 기준 포트를 모르면 엉뚱한 시뮬레이터를 건드리지 않고 실패한다.
        env = {k: v for k, v in ENV.items() if k != "NVR_PORT_BASE"}
        r = subprocess.run(SIM + ["status", "--config", str(CONFIG)], capture_output=True, text=True, encoding="utf-8",
                           errors="replace", env=env, timeout=60)
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn("--port-base", r.stderr)
        r = subprocess.run(sim_cmd("status", self.base, "--json"), capture_output=True, text=True, encoding="utf-8",
                           errors="replace", env=env, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(json.loads(r.stdout)["rtsp_port"], CFG["rtsp_port"])

    # --- 종료(이름 순으로 마지막) ------------------------------------------------------------------------------
    def test_zz_down_leaves_no_process(self):
        st = ctl("/api/status")
        pids = [st["mediamtx_pid"]] + [s["publisher_pid"] for c in st["cameras"] for s in c["streams"]]
        self.assertTrue(all(pids))
        r = subprocess.run(sim_cmd("down", self.base), capture_output=True, text=True, encoding="utf-8",
                           errors="replace", env=ENV, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.proc.wait(30), 0, self.output())
        self.assertFalse(pid_alive(st["pid"]))
        deadline = time.time() + 10
        while any(pid_alive(p) for p in pids) and time.time() < deadline:
            time.sleep(0.2)
        self.assertEqual([p for p in pids if pid_alive(p)], [])
        self.assertFalse((simmedia.run_dir(CFG) / "state.json").exists())
        with self.assertRaises(OSError):
            socket.create_connection(("127.0.0.1", CFG["rtsp_port"]), timeout=1).close()



class AdvertiseHostArgTest(unittest.TestCase):
    """up --advertise-host 가 구성의 advertise_host 를 덮는다 — 루프백 서버의 데모(run-demo)가 자동 검색 XAddrs 를
    127.0.0.1 로 받게(내 LAN 주소를 광고하면 루프백 대역 밖 행이 된다). 시뮬레이터는 띄우지 않는다."""

    def run_up(self, *extra):
        import onvif_sim
        seen = {}
        with unittest.mock.patch.object(onvif_sim, "cmd_up", lambda cfg, args: seen.update(cfg)):
            self.assertEqual(onvif_sim.main(["up", "--config", str(CONFIG), "--port-base", "40000", *extra]), 0)
        return seen

    def test_flag_overrides_config(self):
        self.assertEqual(self.run_up("--advertise-host", "127.0.0.9")["advertise_host"], "127.0.0.9")

    def test_without_flag_keeps_config(self):
        self.assertEqual(self.run_up()["advertise_host"], OFFSETS["advertise_host"])

if __name__ == "__main__":
    unittest.main()
