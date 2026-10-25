# 시험 · 데모용 TLS 인증서

**시험 · 개발 데모 전용이다.** 개인 키가 저장소에 있으므로 운영 서버에 쓰지 않는다.

| 파일 | 내용 |
|---|---|
| `ca.pem` | 시험 CA(EC P-256, `CN=nvr-client test CA`) — 클라이언트 `--ca` 로 준다 |
| `server.pem` | 서버 인증서 체인(서버 → CA). EC P-256 · SHA-256 서명 · SAN `DNS:localhost` · `IP:127.0.0.1` · 2076년까지 |
| `server.key` | `server.pem` 의 개인 키(평문 PEM) |

쓰는 곳: `tests/net/tls_test.cpp`(가짜 TLS 서버) · `.dev/run-demo.ps1` · `scripts/e2e.ps1`(서버가 TLS 판이면
`nvr-server --import-cert server.pem --key server.key` 로 넣고 클라이언트에 `--ca ca.pem` 을 준다).
서버 인증서 저장소는 P-256 또는 RSA 3072 이상만 받는다(libs/nvrtls `validate`).

다시 만들기(Git Bash 의 openssl 3):

```sh
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout ca.key -out ca.pem -days 18250 \
  -subj "/CN=nvr-client test CA" -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign,cRLSign"
openssl ecparam -name prime256v1 -genkey -noout -out server.key
openssl req -new -key server.key -out server.csr -subj "/CN=localhost"
printf "subjectAltName=DNS:localhost,IP:127.0.0.1\nbasicConstraints=CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\n" > ext.cnf
openssl x509 -req -in server.csr -CA ca.pem -CAkey ca.key -CAcreateserial -out server.pem -days 18250 -sha256 -extfile ext.cnf
cat ca.pem >> server.pem   # ca.key · server.csr · ext.cnf · ca.srl 은 지운다
```
