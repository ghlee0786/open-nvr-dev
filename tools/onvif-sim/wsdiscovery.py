"""WS-Discovery(2005/04) Probe 응답. 시뮬레이터의 카메라 전부를 소켓 하나로 대신 응답한다(카메라마다 ProbeMatches 하나).

기본은 슬롯의 유니캐스트 포트(기준 포트 + discovery_port 오프셋)로만 받는다 — 3702 멀티캐스트는 기계 전체가 함께 쓰는
자원이라, 한 PC 에서 여러 시뮬레이터가 함께 돌면 서로의 Probe 에 답하게 된다. multicast=True(--multicast)일 때만
239.255.255.250:3702 에도 가입한다(다른 PC 의 NVR 이 찾게 할 때).
"""
import select
import socket
import struct
import threading
import uuid
import xml.etree.ElementTree as ET

from onvif_camera import child, esc, text

GROUP, PORT = "239.255.255.250", 3702
WSA = "http://schemas.xmlsoap.org/ws/2004/08/addressing"
WSD = "http://schemas.xmlsoap.org/ws/2005/04/discovery"
TYPES = {"NetworkVideoTransmitter", "Device"}


def scope_matches(wanted, scopes):
    """RFC 3986 규칙(기본 MatchBy): 요청 범위가 카메라 범위와 같거나 경로 단위 접두어면 맞다."""
    w = wanted.rstrip("/")
    return any(s == w or s.startswith(w + "/") for s in scopes)


def probe_matches(cam, relates_to, host, seq):
    fixed, conf = cam.scopes()
    return (f'<?xml version="1.0" encoding="UTF-8"?><s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope" '
            f'xmlns:a="{WSA}" xmlns:d="{WSD}" xmlns:dn="http://www.onvif.org/ver10/network/wsdl" '
            f'xmlns:tds="http://www.onvif.org/ver10/device/wsdl"><s:Header><a:MessageID>uuid:{uuid.uuid4()}'
            f"</a:MessageID><a:RelatesTo>{esc(relates_to)}</a:RelatesTo><a:To>{WSA}/role/anonymous</a:To>"
            f"<a:Action>{WSD}/ProbeMatches</a:Action>"
            f'<d:AppSequence InstanceId="1" MessageNumber="{seq}"/></s:Header><s:Body><d:ProbeMatches><d:ProbeMatch>'
            f"<a:EndpointReference><a:Address>urn:uuid:{cam.uuid}</a:Address></a:EndpointReference>"
            f"<d:Types>dn:NetworkVideoTransmitter tds:Device</d:Types><d:Scopes>{esc(' '.join(fixed + conf))}"
            f"</d:Scopes><d:XAddrs>http://{host}:{cam.port}/onvif/device_service</d:XAddrs>"
            f"<d:MetadataVersion>1</d:MetadataVersion></d:ProbeMatch></d:ProbeMatches></s:Body></s:Envelope>")


class Discovery(threading.Thread):
    def __init__(self, sim, bind, port, multicast=False):
        super().__init__(daemon=True, name="ws-discovery")
        self.sim = sim
        self.stop_event = threading.Event()
        self.seq = 0
        # 유니캐스트 포트는 슬롯 것이라 SO_REUSEADDR 없이 연다 — 이미 누가 쓰면 함께 받지 않고 실패한다.
        self.socks = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)]
        try:
            self.socks[0].bind((bind, port))
        except OSError:
            self.socks[0].close()
            raise
        self.multicast = False
        if multicast:
            m = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
            try:
                # 3702 는 Windows 의 Function Discovery 등 다른 프로그램도 쓰므로 함께 쓸 수 있게 연다.
                m.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                m.bind(("", PORT))
                m.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
                             struct.pack("4s4s", socket.inet_aton(GROUP), socket.inet_aton(bind or "0.0.0.0")))
                self.socks.append(m)
                self.multicast = True
            except OSError:  # 루프백에만 묶었거나 멀티캐스트 경로가 없다 — 유니캐스트 Probe 만 받는다
                m.close()

    def run(self):
        while not self.stop_event.is_set():
            try:
                ready = select.select(self.socks, [], [], 0.5)[0]
            except (OSError, ValueError):  # stop() 이 소켓을 닫았다
                break
            for sock in ready:
                try:
                    data, addr = sock.recvfrom(65536)
                except ConnectionResetError:  # Windows: 앞서 보낸 응답의 ICMP 도달 불가
                    continue
                except OSError:
                    return
                try:
                    self.answer(sock, data, addr)
                except ET.ParseError:
                    pass

    def answer(self, sock, data, addr):
        root = ET.fromstring(data)
        probe = child(root, "Body", "Probe")
        if probe is None:
            return
        msg_id = text(root, "Header", "MessageID", default="")
        types_el, scopes_el = child(probe, "Types"), child(probe, "Scopes")
        # QName 의 접두어 선언은 ElementTree 가 남기지 않으므로 로컬 이름으로 비교한다.
        types = {t.split(":")[-1] for t in (types_el.text or "").split()} if types_el is not None else set()
        if not types <= TYPES:
            return
        wanted = (scopes_el.text or "").split() if scopes_el is not None else []
        for cam in self.sim.cameras.values():
            if not cam.up:
                continue
            fixed, conf = cam.scopes()
            if all(scope_matches(w, fixed + conf) for w in wanted):
                self.seq += 1
                sock.sendto(probe_matches(cam, msg_id, self.sim.advertise_host, self.seq).encode(), addr)

    def stop(self):
        self.stop_event.set()
        for sock in self.socks:
            sock.close()
