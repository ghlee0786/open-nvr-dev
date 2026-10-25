# 개발용: 데모 서버의 녹화 구간을 REST(타임라인 · media-endpoint 티켓)와 Media(OPEN_PLAYBACK)로 재생해 본다.
# 클라이언트에 아직 재생 화면이 없어서 서버 쪽 재생 경로를 이것으로 확인한다.
#   python .dev/check-playback.py [--slot 0] [--api https://127.0.0.1:20000] [--user admin] [--password …] [--seconds 20]
# --slot: 데모의 포트 슬롯(.dev/run-demo.ps1 -Slot). 없으면 환경 변수 NVR_PORT_SLOT, 그것도 없으면 0(인자 없이 띄운 데모).
# REST 주소 · 서버 인증서 지문은 그 슬롯의 실행 폴더 data/demo/slot-NN/run.json 에서 읽는다(--api 로 덮어쓴다).
# TLS 판 서버(REST https · Media tls)는 run.json 의 SHA-256 지문으로만 믿는다.
import argparse
import hashlib
import json
import os
import socket
import ssl
import struct
import time
import urllib.request
from pathlib import Path

HDR = struct.Struct("<HBBIII")  # magic · type · flags · stream_id · payload_len · reserved
MAGIC = 0x4D4E
HELLO, HELLO_OK, ERROR, OPEN_PLAYBACK, STREAM_INFO, FRAME, GAP, EOS, PING, PONG = 1, 2, 3, 11, 20, 21, 22, 23, 30, 31


FINGERPRINT = None  # run.json 의 서버 인증서 SHA-256 지문("AA:BB:…") — TLS 연결은 이것과 맞아야 한다


def tls_context():
    # 개발 판 서버는 자체 서명 인증서라 체인 검증 대신 지문을 직접 비교한다(check_pin)
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    return ctx


def check_pin(der, where):
    if FINGERPRINT and hashlib.sha256(der).hexdigest().upper() != FINGERPRINT.replace(":", "").upper():
        raise ssl.SSLError(f"{where} 의 서버 인증서 지문이 run.json 과 다르다")


def rest(api, method, path, token=None, body=None):
    req = urllib.request.Request(api + path, method=method, data=None if body is None else json.dumps(body).encode())
    req.add_header("Content-Type", "application/json")
    if token:
        req.add_header("Authorization", "Bearer " + token)
    with urllib.request.urlopen(req, timeout=30, context=tls_context()) as r:
        return json.load(r)


def send(sock, t, sid, obj=None):
    payload = b"" if obj is None else json.dumps(obj).encode()
    sock.sendall(HDR.pack(MAGIC, t, 0, sid, len(payload), 0) + payload)


def recv_exact(sock, n):
    buf = b""
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("Media 연결이 끊겼다")
        buf += chunk
    return buf


def recv(sock):
    magic, t, flags, sid, n, _ = HDR.unpack(recv_exact(sock, HDR.size))
    if magic != MAGIC:
        raise ValueError("magic 이 틀렸다")
    return t, flags, sid, recv_exact(sock, n)


def main():
    global FINGERPRINT
    ap = argparse.ArgumentParser()
    ap.add_argument("--slot", type=int, default=int(os.environ.get("NVR_PORT_SLOT") or 0), help="데모의 포트 슬롯")
    ap.add_argument("--api", help="REST 주소(기본: 슬롯 실행 폴더의 run.json 의 api_base)")
    ap.add_argument("--user", default="admin")
    ap.add_argument("--password", default="Demo!2026nvr")
    ap.add_argument("--seconds", type=int, default=20, help="몇 초 전부터 재생할지")
    a = ap.parse_args()
    run_file = Path(__file__).resolve().parent.parent / "data" / "demo" / f"slot-{a.slot:02d}" / "run.json"
    run = json.loads(run_file.read_text(encoding="utf-8-sig")) if run_file.is_file() else {}
    FINGERPRINT = run.get("fingerprint")
    if not a.api:
        # run.json 이 없으면 계약 2 의 슬롯 REST 포트(기준 + 0)
        a.api = run.get("api_base") or f"https://127.0.0.1:{20000 + 400 * a.slot}"
    if a.api.startswith("https://"):
        host, port = a.api.removeprefix("https://").rstrip("/").rsplit(":", 1)
        check_pin(ssl.PEM_cert_to_DER_cert(ssl.get_server_certificate((host, int(port)))), a.api)

    token = rest(a.api, "POST", "/api/v1/auth/login", body={"user": a.user, "password": a.password})["token"]
    cams = rest(a.api, "GET", "/api/v1/cameras", token)
    now = int(time.time() * 1e6)
    ok = 0
    for cam in cams:
        tl = rest(a.api, "GET", f"/api/v1/recordings/timeline?cameras={cam['id']}&from={now - 3600 * 10**6}&to={now}",
                  token)
        spans = tl["cameras"][0].get("spans", []) if tl.get("cameras") else []
        recorded_s = sum(s[1] - s[0] for s in spans) / 1e6  # [start_us, end_us]
        start = now - a.seconds * 10**6
        ep = rest(a.api, "GET", f"/api/v1/cameras/{cam['id']}/media-endpoint?mode=playback&from={start}&to={now}", token)
        url = ep["endpoints"][0]["url"]
        host, port = url.split("://", 1)[1].rsplit(":", 1)
        frames = keys = 0
        codec = err = ""
        s = socket.create_connection((host, int(port)), timeout=10)
        if url.startswith("tls://"):
            try:
                s = tls_context().wrap_socket(s)
                check_pin(s.getpeercert(binary_form=True), url)
            except ssl.SSLEOFError:
                # 지금 개발 판 서버는 tls:// 로 알리면서 Media 를 평문으로 연다(핸드셰이크 전에 닫힘) — 평문으로 다시 붙는다
                print(f"  {url}: TLS 핸드셰이크 전에 닫혀 평문으로 다시 붙는다")
                s = socket.create_connection((host, int(port)), timeout=10)
        with s:
            send(s, HELLO, 0, {"client": "check-playback", "ticket": ep["ticket"]})
            t, _, _, p = recv(s)
            if t != HELLO_OK:
                err = p.decode(errors="replace")
            else:
                send(s, OPEN_PLAYBACK, 1, {"stream_id": 1, "cameras": [cam["id"]], "start_us": start, "speed": 1.0})
                deadline = time.time() + 5
                while time.time() < deadline and frames < 50:
                    t, flags, sid, p = recv(s)
                    if t == STREAM_INFO:
                        codec = json.loads(p).get("codec", "")
                    elif t == FRAME:
                        frames += 1
                        keys += struct.unpack_from("<I", p, 8)[0] & 1
                    elif t == ERROR:
                        err = p.decode(errors="replace")
                        break
                    elif t == PING:
                        send(s, PONG, 0)
                    elif t in (EOS,):
                        break
        good = frames > 0 and keys > 0 and not err
        ok += good
        print(f"{cam['name']:<24} 녹화 구간 {len(spans)}개 · {recorded_s:7.1f}초 · 재생 {codec or '-':4} 프레임 {frames}"
              f"(키 {keys}) {'OK' if good else '실패 ' + err}")
    print(f"재생 확인 {ok}/{len(cams)}대")
    return 0 if ok == len(cams) else 1


if __name__ == "__main__":
    raise SystemExit(main())
