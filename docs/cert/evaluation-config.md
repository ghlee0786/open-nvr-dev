# 평가 구성 · 인터페이스 목록

근거: [PRD](../prds/2026-10-23-nvr-요구사항-및-아키텍처.md) R21.4(평가 구성) · R21.5(쓰지 않는 역할 · 라우트 · 포트) · R17.4(전송 보호) ·
R7.9(노드 간 API) · R22.1(평가 운영 환경) · 포트 표. 이 문서는 시험기관 제출용 구성도 · 구현명세서의 인터페이스 장의 바탕이다.
PRD 와 다르면 PRD 가 계약이다.

## 1. 평가 구성

| 구성 | 노드 | 함께 두는 것 | 1차 신청 |
|---|---|---|---|
| A. 단일 | `nvr-server` 1대(관리 + 녹화) | 클라이언트 PC 1 · 재생기(클라이언트 PC 에 설치 가능) · 시험 카메라 · NTP | 포함 |
| B. 이중화 | `nvr-server` 2대(Active/Standby, 각자 관리 + 녹화) + 증인(같은 `nvr-server`, `cluster.role: witness`) | A 와 같음 · 노드 간 경로 mTLS | 포함 |
| C. 확장형 | 관리 클러스터 · 녹화 풀 · 중계 · 보관 | — | **제외** — 출시 빌드에서 코드가 빠진다(`NVR_ENABLE_SCALEOUT=OFF`, R21.5) |

- 다중 노드 시험장 구성 · 확장형 제외 방식이 받아들여지는지는 Q6.7(부록 A 질의 2) — [consulting/](consulting/README.md).
- 평가 운영 환경(R22.1): 서버 Windows Server 2022 x64 · 클라이언트 · 재생기 Windows 10 22H2 / 11 x64 · 서비스 계정 `NT SERVICE\nvr-server` ·
  카메라 전용망(관제망과 분리) · NTP 오차 1초 이내.

### 구성 A — 단일

```text
[관제망 — 클라이언트 · 관리 단말 대역]
  클라이언트 PC: nvr-client.exe · nvr-player.exe · kcrypto.dll
        │
        │ ① REST · SSE   7443/tcp TLS
        │ ② Media        7081/tcp TLS
        ▼
[서버 — Windows Server 2022]
  nvr-server.exe(관리 + 녹화) ── ⑤ kcrypto.dll(같은 DLL 하나)
        ├─ ⑩ stdio ─▶ nvr-export.exe --mux-stdio
        ├─ <data>: nvr.db · recindex.db · keys.db · *.nvb · tls/
        ├─ ⑨ SNTP ─▶ NTP
        └─ ⑪ syslog(TLS, 감사 체크포인트 — 설정한 경우)
        │
        │ ⑥ RTSPS · ⑦ HTTPS ONVIF · ⑧ WS-Discovery 3702/udp(송신만)
        ▼
[카메라 전용망]
  IP 카메라 N대(시험 카메라)

수신 포트: 7443 · 7081 만(7444 없음 · 평문 7080 없음)
```

### 구성 B — 이중화

```text
[관제망] 클라이언트 PC
   │ ① REST · SSE 7443 TLS · ② Media 7081 TLS(Active 로, 장애 조치 뒤 새 Active 로 세션 재개)
   ▼
[NODE-A nvr-server — Active, 관리 + 녹화] ◀── ③ 7444 mTLS ──▶ [NODE-B nvr-server — Standby, 관리 + 녹화]
   │                                                                 │
   └── ④ 7444 mTLS ──▶ [증인 nvr-server — cluster.role: witness] ◀── ④ 7444 mTLS ──┘
   │                                                                 │
   ▼ ⑥ RTSPS · ⑦ ONVIF · ⑧ WS-Discovery                             ▼ (dual_record 카메라만)
[카메라 전용망] IP 카메라 N대

수신 포트: 노드 = 7443 · 7081 · 7444, 증인 = 7444 만
```

## 2. 인터페이스 목록

번호는 구성도의 번호다. "구성" 은 그 인터페이스가 있는 평가 구성이다.

| # | 구간 | 포트 · 전송 | 보호 | 인증 | 구성 | 근거 |
|---|---|---|---|---|---|---|
| ① | 클라이언트 → 서버 REST(JSON) · SSE(`GET /api/v1/events/stream`) · 사용자용 클러스터 API(`whois` · `status` · `switchover` · `GET /cluster/conflicts` · `POST /cluster/conflicts/{id}`) | 7443/tcp | TLS 1.2 이상(ARIA-GCM 우선, TLS 1.3 기본 끔) | 서버 인증서 + 사용자 토큰(`whois` 만 인증 없음) | A · B(클러스터 경로는 B 만) | R12 · R17.4 · R7.9 |
| ② | 클라이언트 → 서버 Media(라이브 · 재생 프레임) | 7081/tcp | TLS 1.2 이상 | 서버 인증서 + HELLO 토큰 · OPEN 티켓 | A · B | R13 · R17.4 |
| ③ | 노드 ↔ 노드(heartbeat · lease · oplog · snapshot · `POST /cluster/conflicts` · spans · audit-checkpoint · revoke · 이벤트 클립 업로드) | 7444/tcp | 상호 TLS | 양쪽 노드 인증서(클러스터 CA, URI SAN `urn:nvr:node:<id>`) · 피어 목록 | B | R7.9 · R17.4 |
| ④ | 노드 → 증인(`/api/v1/witness/lease` · `hold` · `holds`) | 7444/tcp | 상호 TLS | 노드 인증서(증인도 노드 인증서) | B | R7.2 · R7.9 · R17.4 |
| ⑤ | 서버 안 응용 → 암호 모듈 | 프로세스 안 C API(`kcrypto.h`) | 모듈 경계 · 자가시험 · 모듈 HMAC | — | A · B(클라이언트 · 재생기 · nvr-export 도 같은 DLL) | R1.3 · R17.1 |
| ⑥ | 서버 → 카메라 RTSPS(메인 · 서브 스트림, RTP 는 TCP interleaved) | 카메라 포트(보통 322/tcp) | TLS 1.2 이상(인증 구성은 평문 `rtsp://` 에 연결하지 않음) · 카메라 전용망 가정 | 서버 인증서: 카메라 신뢰 규칙(`pinned` · `ca` · `tofu`) · 사용자: RTSP Digest SHA-256 만 | A · B | R3 · R17.4 · R22.1 · Q6.4 |
| ⑦ | 서버 → 카메라 ONVIF(SOAP over HTTPS) | 카메라 포트(보통 443/tcp) | TLS 1.2 이상(인증 구성은 평문 `http://` 를 부르지 않음) · 카메라 전용망 가정 | 서버 인증서: 카메라 신뢰 규칙 · 사용자: TLS 위 WS-Security(거절되면 HTTP Digest SHA-256 만) | A · B | R5 · R17.4 · Q6.4 |
| ⑧ | 서버 → 카메라망 WS-Discovery | 3702/udp 멀티캐스트 239.255.255.250(송신만) | 해당 없음 | 해당 없음 | A · B | 포트 표 · R5 |
| ⑨ | 서버 → NTP(오차 측정 SNTP, 시계 맞춤은 OS) | 123/udp | 해당 없음 | 해당 없음 | A · B | R2.4 · R22.1 |
| ⑩ | 서버 → `nvr-export --mux-stdio` 하위 프로세스(평문 AU + 메타, 키는 넘기지 않음) | 표준 입력 · 출력 | 제한 토큰 · Job Object · 네트워크 없음 · 출력 폴더 ACL | — | A · B | R16 · R22.5 |
| ⑪ | 서버 → syslog(감사 체크포인트, 설정한 경우) | syslog over TLS | TLS | — | A · B(선택) | R8.11 |
| ⑫ | 클라이언트 · 재생기 → 내보내기 묶음 파일 | 파일 | 해시 목록 + 서명 | — | A · B(재생기는 3단계 산출물) | R16 · R21.8 |

**구성에 없는 인터페이스**(출시 빌드에서 빠지거나 열리지 않는다 — R21.5)

| 인터페이스 | 상태 |
|---|---|
| 평문 REST 7080/tcp | `NVR_INSECURE_DEV` 개발 빌드에만 있다. 출시 빌드에는 리스너 · 평문 클라이언트 코드가 없다 |
| 단일 구성의 `/api/v1/cluster/*` · 7444 | 등록하지 않는다 — 인증 여부와 상관없이 404, 7444 는 열지 않는다 |
| 7443 의 노드 간 경로 | 7444 에만 등록한다 — 7443 에서는 404 |
| 중계 · 보관 · `/api/v1/nodes/*`(확장형) | `NVR_ENABLE_SCALEOUT=OFF` 로 코드가 빠진다 |

- 기대 목록 시험: `nvr-server --print-routes --config <구성>` 출력과 `tests/certification/routes-<구성>.txt`(A · B), 수신 소켓 목록 비교(작업 목록 O4).
