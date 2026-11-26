"""카메라 구간 암호화(V10) 시험 — 시뮬레이터를 tls 구성(카메라 한 대: https ONVIF · rtsps 스트림 주소 · HTTP Digest
SHA-256 만)으로 띄워 HTTPS SOAP · Digest SHA-256 · RTSPS DESCRIBE 를 본다. 시험 인증서는 openssl 명령으로 만든다
(없으면 건너뛴다 — 시뮬레이터 자체는 표준 라이브러리만 쓴다).
"""
import copy
import hashlib
import json
import re
import secrets
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import unittest
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
import simmedia  # noqa: E402
import test_onvif_sim as base  # noqa: E402  (모듈로만 가져온다 — 그 시험 클래스를 여기서 다시 모으지 않게)

CLIENT_TLS = ssl.create_default_context()
CLIENT_TLS.check_hostname = False
CLIENT_TLS.verify_mode = ssl.CERT_NONE  # 지문 고정 · TOFU 처럼 인증서는 따로 본다(시뮬레이터 시험이라 보지 않는다)


def https(url, data, headers):
    req = urllib.request.Request(url, data=data, headers=headers)
    try:
        with urllib.request.urlopen(req, timeout=30, context=CLIENT_TLS) as r:
            return r.status, r.headers, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.headers, e.read()


def digest(challenge, user, password, method, uri, algorithm):
    p = {k: a or b for k, a, b in re.findall(r'(\w+)=(?:"([^"]*)"|([^,\s]*))', challenge[7:])}
    h = {"MD5": hashlib.md5, "SHA-256": hashlib.sha256}[algorithm]
    H = lambda s: h(s.encode()).hexdigest()  # noqa: E731
    cnonce, nc = secrets.token_hex(8), "00000001"
    ha1, ha2 = H(f"{user}:{p['realm']}:{password}"), H(f"{method}:{uri}")
    if p.get("qop"):
        resp = H(f"{ha1}:{p['nonce']}:{nc}:{cnonce}:auth:{ha2}")
        tail = f', qop=auth, nc={nc}, cnonce="{cnonce}"'
    else:
        resp, tail = H(f"{ha1}:{p['nonce']}:{ha2}"), ""
    return (f'Digest username="{user}", realm="{p["realm"]}", nonce="{p["nonce"]}", uri="{uri}", '
            f'algorithm={algorithm}, response="{resp}"{tail}')


@unittest.skipUnless(shutil.which("openssl"), "openssl 명령이 없어 시험 인증서를 만들 수 없다")
class OnvifSimTlsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        tmp = Path(cls.tmp.name)
        subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes",
                        "-keyout", str(tmp / "key.pem"), "-out", str(tmp / "cert.pem"), "-days", "2",
                        "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1"],
                       check=True, capture_output=True)
        cfg = copy.deepcopy(base.OFFSETS)
        cfg.pop("_path", None)
        cfg["media_dir"] = str(simmedia.media_dir(base.OFFSETS))
        cfg["tls"] = {"cert": "cert.pem", "key": "key.pem"}
        cam = copy.deepcopy(base.OFFSETS["cameras"][1])  # t02 — 영상은 기본 시험과 같은 파일
        cam.update({"port": base.OFFSETS["cameras"][0]["port"], "https": True, "rtsps": True, "digest": ["SHA-256"]})
        cfg["cameras"] = [cam]
        cls.config = tmp / "cameras_tls.json"
        cls.config.write_text(json.dumps(cfg, ensure_ascii=False), encoding="utf-8")
        r = subprocess.run(base.SIM + ["setup", "--config", str(cls.config)], capture_output=True, text=True,
                           encoding="utf-8", errors="replace", env=base.ENV, timeout=1200)
        if r.returncode:
            raise AssertionError(f"setup 실패:\n{r.stdout}\n{r.stderr}")
        cls.base, cls.block = base.take_block()
        cls.cfg = simmedia.apply_port_base(simmedia.load_config(cls.config), cls.base)
        cls.cam = cls.cfg["cameras"][0]
        cls.log = tempfile.TemporaryFile()
        cls.proc = subprocess.Popen(cls.cmd("up"), stdout=cls.log, stderr=subprocess.STDOUT, env=base.ENV)
        st = base.wait_sim(cls.proc, cls.cfg["control_port"])
        if not (st and st["ready"]):
            cls.log.seek(0)
            out = cls.log.read().decode("utf-8", errors="replace")
            cls.tearDownClass()
            raise AssertionError(f"시뮬레이터가 준비되지 않았다:\n{out}")

    @classmethod
    def cmd(cls, command):
        return base.SIM + [command, "--config", str(cls.config), "--port-base", str(cls.base)]

    @classmethod
    def tearDownClass(cls):
        if cls.proc.poll() is None:
            subprocess.run(cls.cmd("down"), capture_output=True, env=base.ENV, timeout=60)
            try:
                cls.proc.wait(30)
            except subprocess.TimeoutExpired:
                cls.proc.kill()
                cls.proc.wait()
        shutil.rmtree(simmedia.run_dir(cls.cfg), ignore_errors=True)
        cls.log.close()
        cls.block.close()
        cls.tmp.cleanup()

    def soap(self, body, algorithm=None):
        env = (f'<?xml version="1.0" encoding="UTF-8"?><s:Envelope {base.NS_DECL}><s:Body>{body}</s:Body>'
               "</s:Envelope>").encode()
        url, path = f"https://127.0.0.1:{self.cam['port']}/onvif/device_service", "/onvif/device_service"
        hdrs = {"Content-Type": "application/soap+xml; charset=utf-8"}
        status, rh, data = https(url, env, hdrs)
        if algorithm and status == 401:
            hdrs["Authorization"] = digest(rh["WWW-Authenticate"], "admin", self.cam["users"][0]["password"], "POST",
                                           path, algorithm)
            status, rh, data = https(url, env, hdrs)
        return status, rh, ET.fromstring(data) if data else None

    def test_https_services_advertise_https(self):
        st, _, r = self.soap("<tds:GetServices><tds:IncludeCapability>false</tds:IncludeCapability></tds:GetServices>")
        self.assertEqual(st, 200)
        xaddrs = [x.text for x in r.iterfind(".//tds:XAddr", base.NS)]
        self.assertTrue(xaddrs)
        self.assertTrue(all(x.startswith(f"https://127.0.0.1:{self.cam['port']}/") for x in xaddrs), xaddrs)

    def test_digest_sha256_only(self):
        st, rh, _ = self.soap("<tds:GetDeviceInformation/>")
        self.assertEqual(st, 401)
        self.assertIn("algorithm=SHA-256", rh["WWW-Authenticate"])
        st, _, _ = self.soap("<tds:GetDeviceInformation/>", "SHA-256")
        self.assertEqual(st, 200)
        st, _, _ = self.soap("<tds:GetDeviceInformation/>", "MD5")  # 주지 않은 알고리즘
        self.assertEqual(st, 401)

    def test_stream_uri_is_rtsps_and_describe_works(self):
        st, _, r = self.soap("<trt:GetStreamUri><trt:StreamSetup><tt:Stream>RTP-Unicast</tt:Stream><tt:Transport>"
                             "<tt:Protocol>RTSP</tt:Protocol></tt:Transport></trt:StreamSetup>"
                             "<trt:ProfileToken>Profile_main</trt:ProfileToken></trt:GetStreamUri>", "SHA-256")
        self.assertEqual(st, 200)
        uri = r.find(".//tt:Uri", base.NS).text
        self.assertEqual(uri, f"rtsps://127.0.0.1:{self.cfg['rtsps_port']}/{self.cam['id']}/main")
        # RTSPS DESCRIBE(TLS 위 RTSP) — mediamtx 가 TLS 로 받고 Digest 로 계정을 본다.
        with socket.create_connection(("127.0.0.1", self.cfg["rtsps_port"]), timeout=15) as raw:
            with CLIENT_TLS.wrap_socket(raw) as s:
                self.assertIn(s.version(), ("TLSv1.2", "TLSv1.3"))

                def describe(cseq, authz=None):
                    req = f"DESCRIBE {uri} RTSP/1.0\r\nCSeq: {cseq}\r\nAccept: application/sdp\r\n"
                    s.sendall((req + (f"Authorization: {authz}\r\n" if authz else "") + "\r\n").encode())
                    data = b""
                    while b"\r\n\r\n" not in data:
                        data += s.recv(4096)
                    head, _, rest = data.partition(b"\r\n\r\n")
                    m = re.search(rb"Content-Length: *(\d+)", head, re.I)
                    while m and len(rest) < int(m.group(1)):
                        rest += s.recv(4096)
                    return head.decode(), rest.decode(errors="replace")

                head, _ = describe(1)
                self.assertTrue(head.startswith("RTSP/1.0 401"), head)
                challenges = re.findall(r"WWW-Authenticate: *(Digest [^\r\n]+)", head, re.I)
                self.assertTrue(challenges, head)
                c = challenges[0]
                alg = "SHA-256" if "SHA-256" in c.upper() else "MD5"
                head, sdp = describe(2, digest(c, "admin", self.cam["users"][0]["password"], "DESCRIBE", uri, alg))
                self.assertTrue(head.startswith("RTSP/1.0 200"), head)
                self.assertIn("m=video", sdp)


if __name__ == "__main__":
    unittest.main()
