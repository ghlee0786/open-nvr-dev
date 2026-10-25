"""ONVIF 시뮬레이터 통합 시험 — 작은 구성(카메라 2대 · 저해상도)으로 up 한 뒤 SOAP 서비스 · 인증 · 이벤트 · RTSP ·
고장 주입 · WS-Discovery · down 을 확인한다. mediamtx · ffmpeg 가 없으면 setup 이 실패해 시험이 실패한다(건너뛰지 않음).

  python -m unittest discover -s tools/onvif-sim/tests -v
"""
import base64
import hashlib
import json
import os
import re
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request
import uuid
import xml.etree.ElementTree as ET
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
SIM_DIR = HERE.parent
sys.path.insert(0, str(SIM_DIR))
import simmedia  # noqa: E402
from onvif_sim import http_json, pid_alive  # noqa: E402

# 포트는 고정하지 않는다: cameras_test.json 의 포트(0)를 실행마다 OS 가 고른 빈 포트로 채운 구성을 임시 폴더에 써서
# up 한다 — ctest 병렬 실행 · 같은 PC 의 다른 빌드와 겹쳐도 부딪히지 않게.
TMP = Path(tempfile.mkdtemp(prefix="onvif-sim-test-"))
CONFIG = TMP / "cameras_test.json"
CFG = json.loads((HERE / "cameras_test.json").read_text(encoding="utf-8"))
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


def assign_ports():
    """빈 포트를 OS 에 받아(0 으로 bind) CFG 에 채우고 CONFIG 에 쓴다. 다 고를 때까지 소켓을 쥐고 있어 서로 겹치지 않는다.
    mediamtx 는 RTP · RTCP 를 rtp_port · rtp_port+1(UDP)에 여니 둘 다 빈 짝을 고른다."""
    held = []

    def take(kind, port=0):
        s = socket.socket(socket.AF_INET, kind)
        s.bind(("127.0.0.1", port))
        held.append(s)
        return s.getsockname()[1]

    try:
        for key in ("control_port", "rtsp_port", "mediamtx_api_port"):
            CFG[key] = take(socket.SOCK_STREAM)
        for cam in CFG["cameras"]:
            cam["port"] = take(socket.SOCK_STREAM)
        CFG["discovery_port"] = take(socket.SOCK_DGRAM)
        while True:
            rtp = take(socket.SOCK_DGRAM)
            if rtp % 2 == 0 and rtp < 65535:
                try:
                    take(socket.SOCK_DGRAM, rtp + 1)
                    CFG["rtp_port"] = rtp
                    break
                except OSError:
                    pass
    finally:
        for s in held:
            s.close()
    CONFIG.write_text(json.dumps(CFG, ensure_ascii=False, indent=1), encoding="utf-8")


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
        assign_ports()
        r = subprocess.run(SIM + ["setup", "--config", str(CONFIG)], capture_output=True, text=True, encoding="utf-8",
                           errors="replace", env=ENV, timeout=1200)
        if r.returncode:
            shutil.rmtree(TMP, ignore_errors=True)
            raise AssertionError(f"setup 실패(mediamtx · ffmpeg 가 nvr-deps 에 있어야 한다):\n{r.stdout}\n{r.stderr}")
        # 고른 포트를 닫은 뒤 시뮬레이터 · mediamtx 가 열기 전에 다른 프로세스가 가져갈 수 있다 — 그러면 새 포트로 다시 띄운다.
        for attempt in range(3):
            if attempt:
                assign_ports()
            cls.log = tempfile.TemporaryFile()
            cls.proc = subprocess.Popen(SIM + ["up", "--config", str(CONFIG)], stdout=cls.log, stderr=subprocess.STDOUT,
                                        env=ENV)
            # 준비 = 제어 API 가 응답하고 모든 카메라 HTTP · 스트림이 섰다. Discovery 는 열지 못해도 시뮬레이터가 계속 돌므로
            # 따로 본다.
            deadline = time.time() + 90
            st = None
            while time.time() < deadline and cls.proc.poll() is None:
                try:
                    st = ctl("/api/status")
                    if st["ready"]:
                        break
                except OSError:
                    pass
                time.sleep(0.5)
            if st and st["ready"] and st["discovery"]:
                return
            out = cls.output()
            cls._teardown()
            cls.log.close()
            if attempt == 2:
                shutil.rmtree(TMP, ignore_errors=True)  # setUpClass 가 실패하면 tearDownClass 는 돌지 않는다
                raise AssertionError(f"시뮬레이터가 준비되지 않았다:\n{out}")

    @classmethod
    def output(cls):
        cls.log.seek(0)
        return cls.log.read().decode("utf-8", errors="replace")

    @classmethod
    def _teardown(cls):
        if cls.proc.poll() is None:
            subprocess.run(SIM + ["down", "--config", str(CONFIG)], capture_output=True, env=ENV, timeout=60)
            try:
                cls.proc.wait(30)
            except subprocess.TimeoutExpired:
                cls.proc.kill()
                cls.proc.wait()
        # 실행 폴더(sim-media/run-<제어 포트>)는 포트가 실행마다 달라 쌓이므로 지운다.
        shutil.rmtree(simmedia.run_dir(CFG), ignore_errors=True)

    @classmethod
    def tearDownClass(cls):
        cls._teardown()
        cls.log.close()
        shutil.rmtree(TMP, ignore_errors=True)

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
    def _probe(self, types="dn:NetworkVideoTransmitter", scopes=""):
        msg_id = f"uuid:{uuid.uuid4()}"
        sc = f"<d:Scopes>{scopes}</d:Scopes>" if scopes else ""
        probe = (f'<?xml version="1.0" encoding="UTF-8"?><s:Envelope xmlns:s="{NS["s"]}" xmlns:a="{NS["a"]}" '
                 f'xmlns:d="{NS["d"]}" xmlns:dn="http://www.onvif.org/ver10/network/wsdl" xmlns:tds="{NS["tds"]}">'
                 f"<s:Header><a:MessageID>{msg_id}</a:MessageID><a:To>urn:schemas-xmlsoap-org:ws:2005:04:discovery"
                 f"</a:To><a:Action>http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe</a:Action></s:Header>"
                 f"<s:Body><d:Probe><d:Types>{types}</d:Types>{sc}</d:Probe></s:Body></s:Envelope>")
        out = []
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.settimeout(0.5)
            s.sendto(probe.encode(), ("127.0.0.1", CFG["discovery_port"]))
            deadline = time.time() + 2
            while time.time() < deadline:
                try:
                    out.append(ET.fromstring(s.recvfrom(65536)[0]))
                except socket.timeout:
                    pass
        for r in out:
            self.assertEqual(r.findtext(".//a:RelatesTo", namespaces=NS), msg_id)
        return [r.find(".//d:ProbeMatches/d:ProbeMatch", NS) for r in out]

    def test_discovery_unicast(self):
        matches = self._probe()
        self.assertEqual(len(matches), 2)
        by_port = {m.findtext("d:XAddrs", namespaces=NS): m for m in matches}
        self.assertEqual(set(by_port), {f"http://127.0.0.1:{c['port']}/onvif/device_service" for c in (T01, T02)})
        m = by_port[f"http://127.0.0.1:{T01['port']}/onvif/device_service"]
        self.assertEqual(m.findtext("d:Types", namespaces=NS), "dn:NetworkVideoTransmitter tds:Device")
        scopes = m.findtext("d:Scopes", namespaces=NS).split()
        self.assertIn("onvif://www.onvif.org/name/Test%20PTZ", scopes)
        self.assertIn("onvif://www.onvif.org/location/test/lab/bench-1", scopes)
        self.assertTrue(m.findtext("a:EndpointReference/a:Address", namespaces=NS).startswith("urn:uuid:"))

        self.assertEqual(len(self._probe("tds:Device")), 2)
        g = self._probe(scopes="onvif://www.onvif.org/Profile/G")
        self.assertEqual([x.findtext("d:XAddrs", namespaces=NS) for x in g],
                         [f"http://127.0.0.1:{T01['port']}/onvif/device_service"])
        self.assertEqual(self._probe("dn:Printer"), [])

    # --- 종료(이름 순으로 마지막) ------------------------------------------------------------------------------
    def test_zz_down_leaves_no_process(self):
        st = ctl("/api/status")
        pids = [st["mediamtx_pid"]] + [s["publisher_pid"] for c in st["cameras"] for s in c["streams"]]
        self.assertTrue(all(pids))
        r = subprocess.run(SIM + ["down", "--config", str(CONFIG)], capture_output=True, text=True, encoding="utf-8",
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


if __name__ == "__main__":
    unittest.main()
