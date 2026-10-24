# 개발용: 데모 서버의 녹화 구간을 REST(타임라인 · media-endpoint 티켓)와 Media(OPEN_PLAYBACK)로 재생해 본다.
# 클라이언트에 아직 재생 화면이 없어서 서버 쪽 재생 경로를 이것으로 확인한다.
#   python .dev/check-playback.py [--api http://127.0.0.1:17080] [--user admin] [--password …] [--seconds 20]
import argparse
import json
import socket
import struct
import time
import urllib.request

HDR = struct.Struct("<HBBIII")  # magic · type · flags · stream_id · payload_len · reserved
MAGIC = 0x4D4E
HELLO, HELLO_OK, ERROR, OPEN_PLAYBACK, STREAM_INFO, FRAME, GAP, EOS, PING, PONG = 1, 2, 3, 11, 20, 21, 22, 23, 30, 31


def rest(api, method, path, token=None, body=None):
    req = urllib.request.Request(api + path, method=method, data=None if body is None else json.dumps(body).encode())
    req.add_header("Content-Type", "application/json")
    if token:
        req.add_header("Authorization", "Bearer " + token)
    with urllib.request.urlopen(req, timeout=30) as r:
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
    ap = argparse.ArgumentParser()
    ap.add_argument("--api", default="http://127.0.0.1:17080")
    ap.add_argument("--user", default="admin")
    ap.add_argument("--password", default="Demo!2026nvr")
    ap.add_argument("--seconds", type=int, default=20, help="몇 초 전부터 재생할지")
    a = ap.parse_args()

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
        host, port = ep["endpoints"][0]["url"].removeprefix("tcp://").rsplit(":", 1)
        frames = keys = 0
        codec = err = ""
        with socket.create_connection((host, int(port)), timeout=10) as s:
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
