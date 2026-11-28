"""헤디드 장애 조치 E2E 의 시험 PKI — 두 노드 + 증인을 한 PC 에서 띄울 때 쓴다(.dev/run-demo.ps1 -Cluster).

  python scripts/e2e/cluster_pki.py <폴더> node-a node-b witness

libs/nvrtls/src/test_pki.cpp(makePki)와 같은 모양을 만든다:
  ca.crt · ca.key        클러스터 CA(P-256 · CA:TRUE pathlen 0 · keyCertSign · cRLSign)
  <id>.crt · .key        노드 인증서(SAN URI:urn:nvr:node:<id> · DNS:localhost · IP:127.0.0.1 · serverAuth+clientAuth)
                         → nvr-server --import-node-cert <crt> --key <key> --cluster-ca ca.crt
  server.crt · .key      REST · Media 서버 인증서(SAN DNS:localhost · IP:127.0.0.1 · serverAuth) — 두 노드에 같은 것을
                         --import-cert 로 넣어 클라이언트가 지문 하나(--fingerprint)로 두 노드를 다 믿게 한다.
이미 ca.crt 가 있으면 아무것도 바꾸지 않는다(데이터 폴더에 넣은 인증서와 짝이 맞아야 한다).
"""
import datetime
import ipaddress
import sys
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

DAYS = 3650


def write_key(path: Path, key) -> None:
    path.write_bytes(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                       serialization.NoEncryption()))


def issue(subject_cn: str, key, issuer_name, issuer_key, *, ca: bool, sans=(), eku=()):
    now = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(hours=1)
    b = (x509.CertificateBuilder()
         .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, subject_cn)]))
         .issuer_name(issuer_name or x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, subject_cn)]))
         .public_key(key.public_key())
         .serial_number(x509.random_serial_number())
         .not_valid_before(now)
         .not_valid_after(now + datetime.timedelta(days=DAYS)))
    if ca:
        b = b.add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
        b = b.add_extension(x509.KeyUsage(False, False, False, False, False, True, True, False, False), critical=True)
    else:
        b = b.add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
        b = b.add_extension(x509.KeyUsage(True, False, False, False, False, False, False, False, False), critical=True)
        b = b.add_extension(x509.ExtendedKeyUsage(list(eku)), critical=False)
        b = b.add_extension(x509.SubjectAlternativeName(list(sans)), critical=False)
    return b.sign(issuer_key or key, hashes.SHA256())


def leaf(out: Path, name: str, ca_cert, ca_key, sans, eku) -> None:
    key = ec.generate_private_key(ec.SECP256R1())
    cert = issue(name, key, ca_cert.subject, ca_key, ca=False, sans=sans, eku=eku)
    (out / f"{name}.crt").write_bytes(cert.public_bytes(serialization.Encoding.PEM))
    write_key(out / f"{name}.key", key)


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    out = Path(sys.argv[1])
    if (out / "ca.crt").exists():
        return 0
    out.mkdir(parents=True, exist_ok=True)
    ca_key = ec.generate_private_key(ec.SECP256R1())
    ca_cert = issue("NVR E2E Cluster CA", ca_key, None, None, ca=True)
    write_key(out / "ca.key", ca_key)
    local = [x509.DNSName("localhost"), x509.IPAddress(ipaddress.ip_address("127.0.0.1"))]
    leaf(out, "server", ca_cert, ca_key, local, [ExtendedKeyUsageOID.SERVER_AUTH])
    for node in sys.argv[2:]:
        leaf(out, node, ca_cert, ca_key, [x509.UniformResourceIdentifier(f"urn:nvr:node:{node}")] + local,
             [ExtendedKeyUsageOID.SERVER_AUTH, ExtendedKeyUsageOID.CLIENT_AUTH])
    (out / "ca.crt").write_bytes(ca_cert.public_bytes(serialization.Encoding.PEM))  # 마지막에 — 다 만들어졌다는 표시
    return 0


if __name__ == "__main__":
    sys.exit(main())
