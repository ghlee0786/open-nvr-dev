# 씨앗 코퍼스를 만든다(PRD R23) — 파일은 <대상>/corpus/ 에 저장소 시험 자료로 남기고, 이 스크립트는 다시 만들 때 쓴다.
#   python -I apps/nvr-server/tests/fuzz/gen_corpus.py
# 내용은 mediamtx 와 주고받는 순서(OPTIONS → DESCRIBE 401 → DESCRIBE → SETUP → PLAY → 인터리브 RTP/RTCP)와
# rtsp · onvif 시험의 샘플을 따랐다. 제조사 SOAP · ProbeMatch 샘플은 tests/onvif/data 를 그대로 씨앗으로 쓴다(CMakeLists.txt).
# nvb_reader 의 seed.nvb 는 BlockWriter 로만 만들 수 있어 fuzz_nvb_make_seed 가 만든다.
import os
import struct

root = os.path.dirname(os.path.abspath(__file__))


def put(target, name, data):
    d = os.path.join(root, target, 'corpus')
    os.makedirs(d, exist_ok=True)
    if isinstance(data, str):
        data = data.encode('utf-8')
    with open(os.path.join(d, name), 'wb') as f:
        f.write(data)


def rtp(seq, ts, payload, marker=False, pt=96):
    return struct.pack('>BBHII', 0x80, (0x80 if marker else 0) | pt, seq & 0xFFFF, ts, 0x11223344) + payload


def interleaved(ch, data):
    return b'$' + bytes([ch]) + struct.pack('>H', len(data)) + data


# ---------------------------------------------------------------- SDP(mediamtx 가 준 SDP — sdp_test.cpp 와 같은 것)
sdp_h264 = ('v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=No Name\r\nc=IN IP4 0.0.0.0\r\nt=0 0\r\n'
            'm=video 0 RTP/AVP 96\r\na=control:trackID=0\r\na=rtpmap:96 H264/90000\r\n'
            'a=fmtp:96 packetization-mode=1; profile-level-id=42C01F; sprop-parameter-sets=Z0LAH4xoBQBbsBAeEQjU,aM48gA==\r\n')
sdp_h265 = ('v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=No Name\r\nc=IN IP4 0.0.0.0\r\nt=0 0\r\n'
            'm=video 0 RTP/AVP 96\r\na=control:trackID=0\r\na=rtpmap:96 H265/90000\r\n'
            'a=fmtp:96 sprop-vps=QAEMAf//AWAAAAMAkAAAAwAAAwBdlZgJ; '
            'sprop-sps=QgEBAWAAAAMAkAAAAwAAAwBdoAKAgC0WWVmkkyvAQAAA+kAAF3AC; sprop-pps=RAHBcrRiQA==\r\n'
            'm=audio 0 RTP/AVP 97\r\na=control:trackID=1\r\na=rtpmap:97 mpeg4-generic/48000/2\r\n'
            'a=fmtp:97 streamtype=5; profile-level-id=1; mode=AAC-hbr; sizelength=13; indexlength=3; '
            'indexdeltalength=3; config=1190\r\n')
sdp_mjpeg = ('v=0\r\no=- 1 1 IN IP4 10.0.0.2\r\ns=cam\r\nt=0 0\r\na=control:*\r\n'
             'm=video 0 RTP/AVP 26\r\na=control:rtsp://10.0.0.2/track1\r\na=framerate:15\r\n')
put('sdp', 'h264_mediamtx.sdp', sdp_h264)
put('sdp', 'h265_aac_mediamtx.sdp', sdp_h265)
put('sdp', 'mjpeg_static_pt.sdp', sdp_mjpeg)


# ---------------------------------------------------------------- RTSP 응답 · 인터리브
def resp(lines, body=''):
    head = '\r\n'.join(lines) + '\r\n'
    if body:
        head += 'Content-Length: %d\r\n' % len(body.encode())
    return (head + '\r\n' + body).encode()


options = resp(['RTSP/1.0 200 OK', 'CSeq: 1', 'Server: gortsplib',
                'Public: DESCRIBE, ANNOUNCE, SETUP, PLAY, RECORD, PAUSE, GET_PARAMETER, TEARDOWN'])
unauth = resp(['RTSP/1.0 401 Unauthorized', 'CSeq: 2',
               'WWW-Authenticate: Basic realm="IPCAM"',
               'WWW-Authenticate: Digest realm="IPCAM", nonce="8f1c0a5d2b", algorithm="SHA-256", qop="auth"',
               'WWW-Authenticate: Digest realm="IPCAM", nonce="8f1c0a5d2b", stale=TRUE'])
describe = resp(['RTSP/1.0 200 OK', 'CSeq: 3', 'Content-Base: rtsp://127.0.0.1:8554/cam/',
                 'Content-Type: application/sdp'], sdp_h264)
setup = resp(['RTSP/1.0 200 OK', 'CSeq: 4', 'Session: 6a3f0c1d;timeout=60',
              'Transport: RTP/AVP/TCP;unicast;interleaved=0-1;ssrc=11223344'])
play = resp(['RTSP/1.0 200 OK', 'CSeq: 5', 'Session: 6a3f0c1d',
             'RTP-Info: url=rtsp://127.0.0.1:8554/cam/trackID=0;seq=100;rtptime=9000'])
sps = bytes.fromhex('6742c01f8c6805005bb0101e1108d4')
pps = bytes.fromhex('68ce3c80')
stap = bytes([0x78]) + struct.pack('>H', len(sps)) + sps + struct.pack('>H', len(pps)) + pps
idr = bytes([0x65]) + bytes((i * 7 + 1) & 0xFF for i in range(300))
fu = [bytes([0x7C, 0x85]) + idr[1:101], bytes([0x7C, 0x05]) + idr[101:201], bytes([0x7C, 0x45]) + idr[201:]]
sr = struct.pack('>BBHIIIIII', 0x80, 200, 6, 0x11223344, 0xEB5B6B40, 0x80000000, 9000, 10, 5000)
media = interleaved(0, rtp(100, 9000, stap)) + b''.join(
    interleaved(0, rtp(101 + i, 9000, f, marker=(i == 2))) for i, f in enumerate(fu)) + interleaved(1, sr)
put('rtsp_response', 'options.txt', options)
put('rtsp_response', 'describe_401.txt', unauth)
put('rtsp_response', 'describe_sdp.txt', describe)
put('rtsp_response', 'setup_tcp.txt', setup)
put('rtsp_response', 'play_then_interleaved.bin', play + media)
put('rtsp_response', 'keepalive_and_server_request.txt',
    resp(['RTSP/1.0 200 OK', 'CSeq: 6', 'Session: 6a3f0c1d'], 'ok') +
    resp(['ANNOUNCE rtsp://127.0.0.1:8554/cam RTSP/1.0', 'CSeq: 1', 'X-Long: a', ' continued line']))


# ---------------------------------------------------------------- RTP 패킷열: [코덱] (u16 길이 BE · 패킷)*
def stream(codec, pkts):
    return bytes([codec]) + b''.join(struct.pack('>H', len(p)) + p for p in pkts)


h264_pkts = [rtp(100, 9000, stap)] + [rtp(101 + i, 9000, f, marker=(i == 2)) for i, f in enumerate(fu)] + [
    rtp(104, 12000, bytes([0x41]) + bytes(range(1, 120)), marker=True),
    rtp(106, 15000, bytes([0x41]) + bytes(range(1, 60)), marker=True)]  # 105 손실
put('depacketizer', 'h264_stapa_fua_loss.bin', stream(0, h264_pkts))
vps = bytes.fromhex('40010c01ffff01600000030090000003000003005d959809')
hsps = bytes.fromhex('420101016000000300900000030000030005da00280802d165965a4932bc04000003000400000300bc02')
hpps = bytes.fromhex('4401c172b46240')
ap = bytes([0x60, 0x01]) + b''.join(struct.pack('>H', len(n)) + n for n in (vps, hsps, hpps))
hidr = bytes([0x26, 0x01]) + bytes((i * 5 + 3) & 0xFF for i in range(240))
hfu = [bytes([0x62, 0x01, 0x93]) + hidr[2:82], bytes([0x62, 0x01, 0x13]) + hidr[82:162],
       bytes([0x62, 0x01, 0x53]) + hidr[162:]]
h265_pkts = [rtp(7, 3000, ap)] + [rtp(8 + i, 3000, f, marker=(i == 2)) for i, f in enumerate(hfu)] + [
    rtp(11, 6000, bytes([0x02, 0x01]) + bytes(range(1, 90)), marker=True)]
put('depacketizer', 'h265_ap_fu.bin', stream(1, h265_pkts))
# CSRC 1 · 확장 헤더 · 패딩 3
ext = struct.pack('>BBHII', 0xB1, 0xE0, 5, 9000, 0x11223344) + b'\x09\x09\x09\x09' + \
    b'\xBE\xDE\x00\x01\x07\x07\x07\x07' + bytes([0x65, 0xAA, 0xBB]) + b'\x00\x00\x03'
put('depacketizer', 'h264_csrc_ext_padding.bin', stream(0, [rtp(4, 9000, stap), ext]))

# ---------------------------------------------------------------- RTCP 복합 패킷
cname = b'cam-1'
sdes = struct.pack('>BBHI', 0x81, 202, 0, 0x11223344) + bytes([1, len(cname)]) + cname + b'\x00'
sdes += b'\x00' * ((4 - len(sdes) % 4) % 4)
sdes = sdes[:2] + struct.pack('>H', len(sdes) // 4 - 1) + sdes[4:]
rr = struct.pack('>BBHI', 0x81, 201, 7, 0x55667788) + struct.pack('>IIIIII', 0x11223344, 0x01000005, 120, 3, 0, 0)
put('rtcp', 'sr_sdes.bin', sr + sdes)
put('rtcp', 'rr_then_sr.bin', rr + sr)
put('rtcp', 'sr_ntp_zero.bin', struct.pack('>BBHIIIIII', 0x80, 200, 6, 0x11223344, 0, 0, 9000, 10, 5000))

# ---------------------------------------------------------------- SOAP Fault(제조사 응답 샘플은 tests/onvif/data)
put('soap', 'fault_soap12_not_authorized.xml',
    '<?xml version="1.0" encoding="UTF-8"?><env:Envelope xmlns:env="http://www.w3.org/2003/05/soap-envelope" '
    'xmlns:ter="http://www.onvif.org/ver10/error"><env:Body><env:Fault><env:Code><env:Value>env:Sender</env:Value>'
    '<env:Subcode><env:Value>ter:NotAuthorized</env:Value></env:Subcode></env:Code><env:Reason>'
    '<env:Text xml:lang="en">Sender not Authorized</env:Text></env:Reason></env:Fault></env:Body></env:Envelope>')
put('soap', 'fault_soap11.xml',
    '<?xml version="1.0"?><SOAP-ENV:Envelope xmlns:SOAP-ENV="http://schemas.xmlsoap.org/soap/envelope/"><SOAP-ENV:Body>'
    '<SOAP-ENV:Fault><faultcode>SOAP-ENV:Client</faultcode><faultstring>Action not supported</faultstring>'
    '</SOAP-ENV:Fault></SOAP-ENV:Body></SOAP-ENV:Envelope>')

# ---------------------------------------------------------------- WS-Discovery: 한 메시지에 장치 둘(EPR 없는 장치 포함)
put('ws_discovery', 'two_matches.xml',
    '<?xml version="1.0"?><s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope" '
    'xmlns:a="http://schemas.xmlsoap.org/ws/2004/08/addressing" '
    'xmlns:d="http://schemas.xmlsoap.org/ws/2005/04/discovery"><s:Body><d:ProbeMatches>'
    '<d:ProbeMatch><a:EndpointReference><a:Address>urn:uuid:1</a:Address></a:EndpointReference>'
    '<d:Types>dn:NetworkVideoTransmitter</d:Types><d:Scopes>onvif://www.onvif.org/name/Cam%201 '
    'onvif://www.onvif.org/Profile/Streaming</d:Scopes><d:XAddrs>http://10.0.0.5/onvif/device_service '
    'http://[fe80::1]/onvif/device_service</d:XAddrs></d:ProbeMatch>'
    '<d:ProbeMatch><a:EndpointReference><a:Address></a:Address></a:EndpointReference><d:Scopes></d:Scopes>'
    '<d:XAddrs>http://10.0.0.6/</d:XAddrs></d:ProbeMatch></d:ProbeMatches></s:Body></s:Envelope>')


# ---------------------------------------------------------------- Media 프레이밍: [상한] [조각 크기] 스트림
def msg(t, sid, payload, flags=0):
    return struct.pack('<HBBIII', 0x4D4E, t, flags, sid, len(payload), 0) + payload


hello = msg(1, 0, b'{"proto_version":1,"token":"eyJhbGciOi.x.y","client":"nvr-client/1.0"}')
open_live = msg(10, 0, b'{"req_id":1,"camera_id":"0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10","stream":"main"}')
frame_meta = struct.pack('<qIB3x', 1792800000000000, 1, 1)
frame_times = struct.pack('<qIB3xqq', 1792800000000000, 1, 1, 1000, 2000)
annexb = b'\x00\x00\x00\x01' + sps + b'\x00\x00\x00\x01' + pps + b'\x00\x00\x00\x01' + idr
put('media_framing', 'preauth_hello.bin', bytes([0, 0]) + hello)
put('media_framing', 'c2s_open_ping_close_chunked.bin',
    bytes([1, 7]) + open_live + msg(30, 0, b'') + msg(13, 1001, b'{"reason":"bye"}'))
put('media_framing', 's2c_frames.bin', bytes([2, 0]) + msg(20, 1001, b'{"codec":"h264","width":1280,"height":720}') +
    msg(21, 1001, frame_meta + annexb) + msg(21, 1001, frame_times + annexb, flags=1) + msg(22, 1001, b'{}'))


# ---------------------------------------------------------------- Media HELLO · OPEN 제어 JSON: [인증 뒤 여부] [조각 크기] 스트림
put('media_request', 'preauth_hello_ticket.bin',
    bytes([0, 0]) + msg(1, 0, b'{"proto":1,"ticket":"eyJ1IjoidTEifQ.c2ln","client":"nvr-client/1.0"}'))
put('media_request', 'preauth_hello_token_chunked.bin', bytes([0, 5]) + msg(1, 0, b'{"proto":1,"token":"eyJhbGciOi.x.y"}'))
put('media_request', 'open_live_playback.bin', bytes([1, 0]) +
    msg(10, 1, b'{"camera":"cam-1","stream":"auto","prefetch":true,"tile_px":{"w":640,"h":360},"ticket":"a.b"}') +
    msg(10, 2, b'{"camera":"cam-2","stream":"main"}') +
    msg(11, 3, b'{"cameras":["cam-1","cam-2"],"start_us":1792800000000000,"speed":2.0,"tickets":{"cam-1":"a.b"}}'))

# ---------------------------------------------------------------- 미디어 티켓: [0 문자열 그대로 · 1 본문을 시험 키로 서명] …
# 시험 키는 fuzz.cpp 의 kKey 와 같은 고정 값(비밀 아님). HMAC 은 씨앗을 만들 때만 파이썬으로 계산한다.
import base64
import hashlib
import hmac

ticket_key = b'nvr-fuzz-ticket-key-not-a-secret'
now_us = 1792800000000000


def b64url(b):
    return base64.urlsafe_b64encode(b).rstrip(b'=')


def body(exp, sid='s-1', rv=7):
    s = '{"u":"u-1","cam":"cam-1","ops":3,"from":1792700000000000,"to":1792800000000000,"exp":%d' % exp
    if sid is not None:
        s += ',"sid":"%s"' % sid
    if rv is not None:
        s += ',"rv":%d' % rv
    return (s + '}').encode()


def signed(b):
    head = b64url(b)
    return head + b'.' + b64url(hmac.new(ticket_key, head, hashlib.sha256).digest())


put('media_ticket', 'signed_ok.bin', bytes([0]) + signed(body(now_us + 60000000)))
put('media_ticket', 'signed_expired.bin', bytes([0]) + signed(body(now_us - 1)))
put('media_ticket', 'bad_signature.bin', bytes([0]) + signed(body(now_us + 60000000))[:-2] + b'AA')
put('media_ticket', 'body_ok.bin', bytes([1]) + body(now_us + 60000000))
put('media_ticket', 'body_no_sid_no_rv.bin', bytes([1]) + body(now_us + 60000000, sid=None, rv=None))
put('media_ticket', 'body_wrong_types.bin', bytes([1]) + b'{"u":1,"cam":"c","ops":-1,"from":"x","to":0,"exp":0,"sid":"s"}')

# ---------------------------------------------------------------- REST DTO: [0 LoginRequest · 1 Camera · 2 User · 3 RoleProfile] 본문
put('rest_dto', 'login.json', bytes([0]) + b'{"user":"admin","password":"pw","force":true}')
put('rest_dto', 'camera.json', bytes([1]) + (
    b'{"name":"cam 1","host":"10.0.0.5","http_port":80,"enabled":true,"username":"u","password":"p",'
    b'"media_profiles":[{"token":"p0","codec":"h264","width":1920,"height":1080,"fps":30.0}],'
    b'"recording":{"mode":"continuous","retention_days":30,"dual_record":false},'
    b'"credential_hosts":["10.0.0.5"],"capabilities":{"ptz":true},"max_sessions":null}'))
put('rest_dto', 'user.json', bytes([2]) + b'{"username":"kim","display_name":"Kim","roles":["r-1"],"enabled":true,"password":"x"}')
put('rest_dto', 'role.json', bytes([3]) + (
    b'{"name":"op","global":["live"],"camera_rules":[{"scope":"camera","target":"cam-1","perms":["live"]}],'
    b'"playback_limit_hours":24,"ptz_priority":60,"allowed_ips":["10.0.0.0/8"]}'))
