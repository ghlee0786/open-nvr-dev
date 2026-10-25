<div align="center">

<img src="assets/icons/client/nvr-client.svg" width="96" alt="Open NVR 아이콘">

# Open NVR

**녹화가 1순위인 NVR/VMS — KCMVP 대응 암호 · 이중화 · 수천 채널까지 확장하는 구조**

[![License: Apache-2.0](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![Qt 6.8 LTS](https://img.shields.io/badge/Qt-6.8%20LTS-41CD52?logo=qt&logoColor=white)
![플랫폼: Windows, Linux 계획](https://img.shields.io/badge/%ED%94%8C%EB%9E%AB%ED%8F%BC-Windows%20%C2%B7%20Linux%20%EA%B3%84%ED%9A%8D-555)
![상태: 개발 중](https://img.shields.io/badge/%EC%83%81%ED%83%9C-%EA%B0%9C%EB%B0%9C%20%EC%A4%91-orange)

<img src="docs/readme/hero.svg" width="880" alt="IP 카메라의 메인 스트림은 녹화 노드에서 암호화되어 저장되고, 서브 스트림은 LiveHub 를 거쳐 클라이언트 그리드로 간다">

<em>카메라 → 녹화 노드(암호화 저장) → 클라이언트 그리드: 메인 스트림은 녹화로, 서브 스트림은 라이브로 갈라진다.</em>

</div>

---

## Open NVR 은

IP 카메라 영상을 녹화 · 관제하는 서버와 클라이언트다. 공공기관 납품을 염두에 두고 국가 보안기능 시험에 대비해 설계했다.

- **녹화가 먼저다.** 카메라 연결이 흔들려도 녹화 공백을 최소로, 전원이 나가도 인덱스가 깨지지 않게, 디스크가 차도 서비스가 멈추지 않게 만든다.
- **서버는 영상을 디코딩하지 않는다.** 받은 NAL 을 그대로 암호화 · 저장 · 중계하므로 채널당 CPU 가 적고 화질 손실이 없다.
- **한 실행 파일, 여러 역할.** `nvr-server` 하나가 설정에 따라 관리 · 녹화 · 미디어 · 증인 · 중계 · 보관 역할을 켠다. 작은 현장은 한 대, 큰 현장은 역할별로 나눈다.
- **서버는 헤드리스다.** Windows 서비스 / systemd 로 돌고 화면이 없다. 관리는 클라이언트와 REST API 로 한다.
- **클라이언트는 Qt 6.8 Widgets** 로 만든 관제 프로그램이다. 새 버전이 나오면 GitHub Releases 에서 확인해 사용자에게 업데이트할지 알린다.

전체가 **C++20**(서버 · 공용 라이브러리 · 클라이언트)이고, 시험용 더미 카메라만 Python 이다.

## 진행 상태

2026-10-24 기준. 서버 · 더미 카메라 10대 · 클라이언트를 함께 띄우면 10대 모두 녹화되고 클라이언트 그리드에 라이브 영상이 나온다(H.264 · H.265 하드웨어 디코딩). 자동 시험 약 620개.

| 영역 | 내용 | 상태 |
|---|---|---|
| 서버 핵심 | 수집 · 녹화(암호화) · 라이브 · 재생 · REST · ONVIF 자동 등록 · 권한 · 이중화, 실제 서버와 클라이언트를 붙인 종단 시험 | 완료 |
| 암호 모듈 | `kcrypto` — 공유 라이브러리 하나가 모듈 경계 · 자가시험 · 상태기계 · KBKDF · ECDH · ECDSA · 시험 벡터 응답 도구 | 완료 |
| 저장 · 내보내기 | 녹화 파일 포맷 v2 · 무결성 검증기 · 복구, 녹화 색인 · 이벤트 색인 분리, 키 저장소(교체 · 백업 · 파기), `nvr-export` 검증 보고 | 완료 |
| 보안 강화 — 전송 · 감사 | TLS(관리 API 7443 · 영상 7081, OpenSSL 3 경계 `libs/nvrtls`), 감사 기록 위변조 방지 체인 · 검증, 입력 상한 · 퍼징, SBOM · 취약점 대조 | 완료 |
| 보안 강화 — 계정 · 이중화 · 운영 | 계정 정책(직무 분리 · 세션 · 관리 단말 IP · 비밀번호), 서비스 등록 · 자가 진단, 이중화 임대 · 펜싱 · 세션 복제 · 노드 간 mTLS, 영상 유출 경로 통제, 설정값 무결성 | 개발 중 |
| 클라이언트 기반 | 서버 연결 · 장애 조치, 영상 수신 · 하드웨어 디코딩, 그리드 · 레이아웃 동기화, 단축키 · 명령 팔레트, 멀티 모니터, 디자인 시스템(다크 · 라이트) | 완료 |
| 클라이언트 화면 | 타임라인 위젯 · 화면 틀 · 헤디드 E2E 시험 기반 완료. 로그인 · 카메라 트리 진행 중. 라이브 작업 공간 · 재생 · 이벤트 검색 · 내보내기 · 설정 화면 예정 | 개발 중 |
| ONVIF 더미 카메라 | [`tools/onvif-sim`](tools/onvif-sim) — 서로 다른 카메라 10대 시뮬레이터 | 완료 |
| CI | GitHub Actions — Windows 빌드 · 시험 통과, Linux 빌드 통과 · 시험 마무리 중 | 진행 중 |
| 설치 · 업그레이드 | Windows Inno Setup 설치 관리자(설정 입력 창 · 업그레이드 때 설정 · 데이터 유지) 완료 — 서버 서비스 등록 명령이 들어오면 서버 설치 완성. Linux .deb/.rpm 예정 | 진행 중 |
| 아이콘 | [`assets/icons`](assets/icons) — 서버 · 클라이언트 아이콘(Windows .ico · Linux hicolor) | 완료 |
| 클라이언트 업데이트 알림 | GitHub Releases 로 새 버전 확인 → 사용자에게 알림 | 예정 |
| 확장 · 인증 대비 | 관리 3대 쿼럼 · 녹화 풀 · 중계 · 보관, 내보내기 전용 재생기, 1주 연속 안정성 시험, 국가 보안기능 시험 신청 | 예정 |

## 주요 기능

설계 기준의 기능 목록이다. 어디까지 구현되었는지는 위 진행 상태 표를 본다.

| 기능 | 내용 |
|---|---|
| 녹화 | 연속 · 스케줄 · 이벤트 녹화. 메인 스트림 = 녹화, 서브 스트림 = 라이브로 채널을 나눈다. I-frame 정렬 세그먼트(길이는 클라이언트에서 설정), 전원 차단 뒤 복구 스캔 |
| 암호화 저장 | 프레임 레코드마다 ARIA-256-GCM(KCMVP 검증대상 알고리즘). 변조 1바이트도 그 레코드에서 걸린다. 키는 카메라 × 날짜 단위 |
| 재생 | 배속 0.1 · 0.5 · 1 · 2 · 4 · 6 · 8 · 16 · 32, 역재생 1 · 4 · 8. 6배속 이상은 I-frame 전용. 타임라인 축척 24h · 12h · 6h · 4h · 1h · 30m · 10m · 5m · 1m, 달력 · seek |
| 이벤트 | ONVIF PullPoint 로 카메라 이벤트(모션 · 탬퍼 · 입력 등) 수신, 이벤트 전후 클립(암호화) 저장, 이벤트 검색 · 그 시점 재생 |
| ONVIF 자동 등록 | WS-Discovery 로 찾고, 등록할 때 기능 전체를 한 번 조사해 DB 에 저장 — 재시작 때 카메라에 다시 묻지 않는다 |
| 권한 프로파일 | 전역 권한 + 카메라 · 지역 · 그룹 단위 권한 맵. 지역 하위 상속 · deny 우선 · 재생 시간 제한. REST 와 Media 양쪽에서 판정, 모든 조작 감사 기록 |
| 이중화 | Active/Standby + 증인 임대 + 이중 녹화. 장애 시 녹화 공백 약 8~10초, 이중 녹화 카메라는 0초. 클라이언트는 세션을 그대로 이어 받는다 |
| 스트림 사다리 | 타일의 실제 픽셀 높이에 맞는 카메라 프로파일만 받는다. 카메라 동시 세션 한도 안에서 단계를 연다 |
| 저지연 라이브 | GOP 캐시로 즉시 시작, 시스템이 더하는 지연 목표 p50 40ms 미만 |
| 내보내기 | 날짜 · 시각을 지정해 다운로드. `.nvb` 검증 · 복호화 → MP4 리먹스(재인코딩 없음) · 무결성 보고 |
| 관제 화면 | 지역/그룹 카메라 트리 · 드래그 앤 드롭 · 셀 병합 그리드 · 탭 순환 · 멀티 모니터 분리 창 · 단축키 · 화면 구성을 서버에 저장해 다른 PC 에서 복원 |
| 인증 대비 | KCMVP 검증 기준에 맞춘 암호 모듈 구조(암호 연산을 공유 라이브러리 하나로 분리), 국가 보안기능 시험 대비 설계(형상 관리 · SBOM · 무결성 매니페스트) |

## 아키텍처

아래 그림은 설계 기준이며, TLS 처럼 아직 개발 중인 부분이 포함되어 있다.

### 같은 코드 · 다른 배치

<p align="center"><img src="docs/readme/deploy.svg" width="880" alt="단일 · 이중화 · 확장형 배치 비교"></p>

<em>단일 · 이중화 · 확장형은 모두 같은 nvr-server 실행 파일이고, 설정으로 켠 역할 칸만 다르다.</em>

확장형의 녹화 노드는 단일 노드에서 관리 칸만 끈 것이다. 수집 · 녹화 · 암호화 저장 · Media 코드는 그대로이고, 관리 계층의 저장소 구현(SQLite → PostgreSQL)과 노드 간 프로토콜이 더해진다. 기준 노드는 128채널(운영 상한 80% = 102채널) · 1 GbE · 192 TB 다.

### 장애 조치 타임라인

<p align="center"><img src="docs/readme/failover.svg" width="880" alt="장애 조치 녹화 공백 타임라인"></p>

<em>Active 장애부터 Standby 의 첫 IDR 까지 — 계산 5.5~10.5초, 보통 약 8초, 표기 "약 8~10초".</em>

### 키 계층

<p align="center"><img src="docs/readme/keys.svg" width="880" alt="KWK, KEK, DEK, 파일 키 계층과 서버 경계"></p>

<em>KWK → KEK → DEK → 파일 키. 재생 영상은 서버 안에서 복호화해 TLS 로 보내고, DEK 는 서버 밖으로 나가지 않는다.</em>

### 저지연 라이브 경로

<p align="center"><img src="docs/readme/latency.svg" width="880" alt="라이브 프레임 지연 예산"></p>

<em>수신 → GOP 캐시 → TLS → 디코딩 → 표시. 서버 내부 3.6ms, 시스템이 더하는 지연 약 37ms(예시 값).</em>

### 스트림 사다리

<p align="center"><img src="docs/readme/ladder.svg" width="880" alt="그리드 크기별 스트림 사다리"></p>

<em>그리드가 촘촘해질수록 낮은 단계를 받는다 — 8×8 은 서브 스트림의 I-frame 만.</em>

### 포트

| 포트 | 용도 | 보호 |
|---|---|---|
| 7443/tcp | REST API(JSON) · SSE | TLS 1.2 이상(ARIA-GCM 우선) |
| 7081/tcp | Media 프로토콜(라이브 · 재생 프레임) | TLS 1.2 이상 |
| 7444/tcp | 노드 간(하트비트 · 임대 · oplog) — 이중화 구성에서만 | 상호 TLS(mTLS) |
| 3702/udp | WS-Discovery(카메라 검색) | 카메라 전용망 가정 |

TLS 는 보안 강화 작업으로 들어간다. 지금 main 의 서버는 개발용 평문으로 돈다.

## 기술 스택

| 영역 | 사용 |
|---|---|
| 언어 · 빌드 | C++20 · CMake 3.25 이상 · vcpkg(매니페스트) · MSVC 2022 |
| 서버 · 공용 | asio(RTSP · Media) · cpp-httplib(REST · ONVIF SOAP) · SQLite(WAL) · pugixml · spdlog · nlohmann-json |
| 암호 | `libs/kcrypto` — ARIA · LEA · GCM · SHA-2 · HMAC · HMAC_DRBG · PBKDF2 · KBKDF 를 직접 구현, C API(`kcrypto.h`) 하나로만 노출 |
| 전송 보호 | OpenSSL 3.5 LTS(`libs/nvrtls` 의 `TlsProvider` 경계 뒤) |
| 클라이언트 | Qt 6.8 LTS Widgets · FFmpeg 8.1 LGPL 공유 빌드(하드웨어 디코딩) |
| 시험 | GoogleTest · ctest · mediamtx + ffmpeg 시험 카메라 · Python 3.12 더미 카메라 |
| CI · 배포 | GitHub Actions(Windows · Linux) · Inno Setup · .deb/.rpm (예정) |

## 저장소 구조

| 경로 | 내용 |
|---|---|
| [`libs/kcrypto`](libs/kcrypto) | 암호 모듈(공유 라이브러리 = 모듈 경계) · 자가시험 · 벤치 · 시험 벡터 도구 |
| [`libs/nvrcore`](libs/nvrcore) | 공용 모델(JSON) · 시간 · 로깅 · H.264/H.265 NAL 도구 · Media 프로토콜 프레이밍 |
| [`libs/nvrstore`](libs/nvrstore) | `.nvb` 블록 파일 쓰기 · 읽기 · 검증 · 복구 · 녹화 인덱스 · 키 계층 |
| [`apps/nvr-server`](apps/nvr-server) | 서버 — `src/` 아래 rtsp · ingest · record · live · playback · media · onvif · db · auth · api · cluster · app |
| [`libs/nvrtls`](libs/nvrtls) | TLS 경계(`TlsProvider` · 인증서 저장소) — OpenSSL 3 |
| [`apps/nvr-client`](apps/nvr-client) | 클라이언트(Qt 6 Widgets) — 셸 · 서버 연결 · 영상 디코딩 · 그리드 · 화면 · 헤디드 E2E 시험 드라이버 |
| [`apps/nvr-export`](apps/nvr-export) | `.nvb` → 복호화 → MP4 리먹스 · 무결성 보고 CLI |
| [`installer`](installer) | Windows Inno Setup 설치 관리자(서버 · 클라이언트) |
| [`.github/workflows`](.github/workflows) | CI(Windows · Linux) · 야간 시험 |
| [`tools/onvif-sim`](tools/onvif-sim) | ONVIF 더미 카메라 시뮬레이터(개발 · 시험 도구, 제품에 들어가지 않는다) |
| [`tests`](tests) | 루트 스모크 시험 (모듈 시험은 각 모듈의 `tests/`) |
| [`assets/icons`](assets/icons) | 서버 · 클라이언트 아이콘 원본(SVG)과 .ico · PNG |
| [`cmake/NvrDeps.cmake`](cmake/NvrDeps.cmake) | 저장소 밖 의존 폴더 `nvr-deps` 찾기 · FFmpeg 가져오기 |
| [`scripts/check.ps1`](scripts/check.ps1) | 구성 → Release 빌드 → ctest 전체 |
| [`docs/readme`](docs/readme) | 이 README 의 그림 |

새 모듈은 `libs/<이름>/` 이나 `apps/<이름>/` 에 자기 `CMakeLists.txt` 만 두면 루트가 자동으로 포함한다.
## 빌드

### 1. 의존 폴더 `nvr-deps` 준비

외부 의존은 저장소 밖, 저장소와 나란한(또는 더 위의) `nvr-deps` 폴더에 둔다. `cmake/NvrDeps.cmake` 와 `scripts/check.ps1` 이 저장소에서 위로 올라가며 찾고, 다른 곳에 두었다면 환경 변수 `NVR_DEPS` 로 알려 준다.

```text
<작업 폴더>/
├── nvr/                          이 저장소
└── nvr-deps/
    ├── vcpkg/                    vcpkg 클론 + bootstrap (패키지는 vcpkg.json 대로 자동 설치)
    ├── Qt/6.8.x/msvc2022_64/     Qt 6.8 LTS (클라이언트용)
    ├── ffmpeg/                   FFmpeg LGPL 공유 빌드 (include · lib · bin)
    └── mediamtx/                 시험용 RTSP 서버 (통합 시험에 필요)
```

```powershell
git clone https://github.com/microsoft/vcpkg ..\nvr-deps\vcpkg
..\nvr-deps\vcpkg\bootstrap-vcpkg.bat
```

필요한 도구: Windows 10/11 x64, Visual Studio 2022(C++ 데스크톱 워크로드 · CMake 포함), PowerShell.

### 2. 구성 · 빌드 · 시험

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1
```

구성(Visual Studio 17 2022, x64) → Release 빌드 → `ctest` 전체를 차례로 돌린다. 종료 코드 0 이 통과다. 결과물은 `build/check/bin/Release/` 에 생긴다(`-BuildDir` · `-Config` 로 바꿀 수 있다). 통합 시험은 mediamtx 가 없으면 건너뛰지 않고 실패로 알린다.

### 3. 개발(Dev) 판 실행

```powershell
build\check\bin\Release\nvr-server.exe --config nvr-server.json
```

개발 판은 설치하지 않고 빌드 폴더에서 바로 실행하며, 설치판과 충돌하지 않게 둔다. 지금 서버는 설정 파일 하나로 뜨고, 서비스 등록 · 키 보관(DPAPI) · TLS 인증서 준비는 보안 강화 작업에서 바뀐다.

## 설치 (예정)

| 플랫폼 | 형태 |
|---|---|
| Windows | Inno Setup 설치 관리자 — 서버는 Windows 서비스로 등록 |
| Linux | .deb · .rpm 패키지 — 서버는 systemd 서비스 |

업그레이드할 때 설정과 녹화 데이터는 그대로 유지된다. 클라이언트는 새 버전이 나오면 GitHub Releases 를 확인해 알린다.

## 더미 카메라로 시험하기

실제 카메라 없이 Discovery · 기능 조사 · RTSP 수집 · 녹화 · 이벤트 · PTZ · 장애 대응 · 스트림 사다리를 시험하는 ONVIF 카메라 시뮬레이터 [`tools/onvif-sim`](tools/onvif-sim) 이 있다. Python 3.12 표준 라이브러리만 쓰고, 영상은 `nvr-deps` 의 mediamtx · ffmpeg 로 내보낸다. 자세한 내용은 [시뮬레이터 설명](tools/onvif-sim/README.md)에 있다.

```powershell
python tools/onvif-sim/onvif_sim.py setup     # 카메라마다 다른 반복 영상 · 스냅샷을 한 번 인코딩
python tools/onvif-sim/onvif_sim.py up        # 10대 띄우기 (Ctrl+C 로 모두 정리)
python tools/onvif-sim/onvif_sim.py status    # 다른 창에서 상태 보기
python tools/onvif-sim/onvif_sim.py down      # 다른 창에서 내리기
```

| 항목 | 기본 구성 |
|---|---|
| 카메라 | 10대 — H.264 6대 · H.265 4대, 3번째 스트림 3대, GOP 1 · 2 · 3초 |
| 특성 | PTZ 2대 · Profile G(녹화 검색 · 재생) 3대 · IO 2대 · 시계 +7분 1대 · 기본 비밀번호 1대 · Profile S 만 1대 · 90초마다 8초 끊기는 불안정 카메라 1대 |
| ONVIF | SOAP 1.2 — Device · Media · Media2 · PTZ · Imaging · Events(PullPoint) · DeviceIO · Recording/Search/Replay, WS-Discovery |
| 인증 | WS-Security UsernameToken · HTTP Digest, 5회 연속 실패 시 잠금 |
| 포트 | ONVIF HTTP 18081~18090 · RTSP 18554 · 제어 API 127.0.0.1:18000 · WS-Discovery 3702/udp |
| 고장 주입 | 제어 API 로 스트림 멈춤 · RTP 끊기 · 재부팅 · 시계 오차 · 인증 실패 · 이벤트 발생 · 인코더 변경 |

## 문서

| 문서 | 내용 |
|---|---|
| [빌드](#빌드) | 의존 폴더 준비 · 구성 · 빌드 · 시험 |
| CI | GitHub Actions 로 Windows · Linux 에서 빌드 · 시험 (준비 중) |
| [더미 카메라](tools/onvif-sim/README.md) | 시뮬레이터 구성 · 명령 · 카메라 10대 · 제어 API · 알려진 한계 |
| [아이콘](assets/icons/README.md) | 아이콘 파일 · 쓰임 · 다시 만드는 법 |
| [라이선스](LICENSE) · [NOTICE](NOTICE) | Apache-2.0 · 제3자 구성요소 |

## 라이선스

[Apache License 2.0](LICENSE). 제3자 구성요소와 그 라이선스는 [NOTICE](NOTICE) 에 있다 — Qt 6.8(LGPL-3.0) 과 FFmpeg 8.1(LGPL) 은 동적 링크로만 쓰며 사용자가 교체할 수 있다. `kcrypto` 는 KCMVP 검증 기준에 맞춘 구조이며, 아직 검증을 받은 모듈은 아니다.
