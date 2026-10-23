# PLAN — c6: ONVIF(SOAP · WS-Security · WS-Discovery · 기능 조사와 cameras 저장)

factory f-20261023-213639-5880 의 카드 c6. PRD R5(특히 R5.1 · R5.2 · R5.3)와 작업 목표에 적힌 계약을 그대로 구현한다.
쓰기 허용 경로: `apps/nvr-server/src/onvif/**`, `apps/nvr-server/tests/onvif/**`.

## 목표
- `src/onvif` → 정적 라이브러리 `nvrsrv_onvif`(nvrsrv_db · nvrsrv_api · kcrypto · pugixml · httplib · asio 링크), namespace `nvr::server::onvif`.
- soap: SOAP 1.2 봉투, WS-Security UsernameToken PasswordDigest(nonce 16B = kc_random, Created = 지금 + time_offset_ms), httplib POST(application/soap+xml), WS-Security 실패 → HTTP Digest, SOAP Fault 파싱.
- 응답 파서(pugixml, 로컬 이름), discovery(Probe 생성 · ProbeMatch 파싱 · 실제 멀티캐스트), probe 1~10단계, OnvifManager, registerRoutes.
- 시험 `tests/onvif`(고정 샘플 XML: Hikvision · Dahua · Axis 형 + ProbeMatch 2벌, 가짜 ONVIF 장치).
- 기준: `scripts/check.ps1` 통과.

## 진행
- [x] 계약 확인 — ONVIF 계약은 작업 목표 문장에만 있다(factory run.json 의 plan.contracts 에는 c6 절이 없음, 읽기만 함). PRD R5 · R12 · 계약 3(골격) · 계약 5(CameraRepo · ApiServer) 확인
- [x] `soap.h/.cpp` — buildEnvelope · passwordDigest · usernameTokenHeader · createdNow · parseFault · parseUrl/urlString · xmlEscape · SoapClient
- [x] `xml.h` — 로컬 이름 도우미(내부용)
- [x] `parsers.h/.cpp` — 목표에 적힌 응답 전부(Media1 · Media2 따로)
- [x] `discovery.h/.cpp` — buildProbe · parseProbeMatches · discover(asio UDP 멀티캐스트)
- [x] `probe.h/.cpp` — probeDevice(1~10단계, 진행 JSON 콜백) · selectProfiles · deviceServiceUrl
- [x] `onvif_manager.h/.cpp` — OnvifManager · registerRoutes
- [x] 샘플 XML 49개(`tests/onvif/data/{hikvision,dahua,axis,discovery}`) — 모두 well-formed 확인
- [x] 시험 31 case 통과(아래 검증)
- [x] DECISIONS.md(9개)
- [x] 전체 `scripts/check.ps1` 통과 — 아래 "검증"
- 남은 일: 없음(이 카드 범위). 범위 밖으로 남긴 것은 DECISIONS 5(대역 스캔) · 9(감사 로그), PullPoint 이벤트 구독은 다른 카드.

## 코드 위치 · 구조(새로 온 사람용)
- include 는 src 기준: `"onvif/soap.h"`, `"onvif/parsers.h"`, `"onvif/discovery.h"`, `"onvif/probe.h"`, `"onvif/onvif_manager.h"`. `onvif/xml.h` 는 내부 도우미.
- 봉투는 접두사 s · wsse · wsu · tds · trt · tr2 · tt · tptz · timg · tev · tmd · wsnt 를 Envelope 에 미리 선언한다 — 요청 본문은 이 접두사로 쓴다.
- `SoapClient::call(url, body, auth)`: auth 면 WS-Security 를 싣고, 거절(401/403 또는 NotAuthorized 류 Fault)이면 보안 헤더 없이 HTTP Digest(MD5, nvrcore md5Hex — 프로토콜 호환 예외)로 다시 보낸다. 결과 `SoapResult{ok, http_status(연결 실패 0), body, fault, error}`.
- 파서는 모두 봉투 전체를 받는다. 응답 요소(Body 의 자식)의 로컬 이름이 기대와 다르면 nullopt · 빈 결과.
- `probeDevice(ProbeTarget{device_url, username, password}, progress)`: 결과는 cameras 열 이름 그대로 + `steps`. 진행 JSON `{"state","steps":[{"step","name","status","error"?}],"probe_state"?}`. 단계 이름: time · device · services · media · encoder_options · ptz · imaging · events · io · recording.
  - 1단계는 인증 없이 GetSystemDateAndTime → time_offset_ms = 카메라 UTC − 지금(ms), 이후 Created 에 반영.
  - 3단계 GetServices(IncludeCapability) 실패 시 GetCapabilities. 서비스 URL 은 닿은 host(·port)로 바꾼다(DECISIONS 2).
  - 4단계 Media2 먼저, 없거나 실패하면 Media1(서비스 목록이 없으면 device_service 주소로). 프로파일마다 GetStreamUri(RTSP) · GetSnapshotUri.
  - 5~9단계는 서비스가 없으면 skipped. 10단계는 호출 없이 recording · search · replay 유무.
  - capabilities 키: device{hostname, network_interfaces, scopes} · services{versions, capabilities} · media{api} · encoder_options[] · ptz{supported, nodes, configurations, presets} · imaging{video_source, options, settings} · events{topics, motion, tamper, io, analytics} · io{video_sources, digital_inputs, relay_outputs} · audio{sources, supported} · recording{recording, search, replay, edge_backfill}.
- `OnvifManager`: 비밀번호는 `ISecretBox::open("nvr-cred|<id>", password_enc)`. 장치 주소 = onvif_url, 없으면 `http://host:http_port/onvif/device_service`. 저장은 `CameraRepo::updateFields`. 진행은 메모리(map)에 두고, 저장을 마친 뒤에 state=done 으로 바꾼다. probeAsync 는 카메라마다 jthread 하나, 소멸자가 기다린다.
- 라우트: `POST /api/v1/discovery/scan {timeout_ms(500~30000, 기본 3000)}` → 202 `{scan_id}` · `GET /api/v1/discovery/:scan_id` → `{scan_id, state, devices:[DiscoveredDevice + camera_id]}`(최근 16개만 보관) · `POST /api/v1/discovery/probe {host, port, username, password | onvif_url}` → 200 조사 결과(저장 없음) — 셋 다 camera.discover. `POST /api/v1/cameras/:id/probe` → 202 진행 · `GET …/probe` → 진행 — camera.manage, 없는 카메라 404.

## c10(app)에 넘길 것
- `onvif::OnvifManager mgr(db, &secretBox)` → `onvif::registerRoutes(api, mgr)`(api.start 전) → 시작 뒤 `mgr.startupCheck()`.
- 소멸 순서: ApiServer 를 먼저 멈추고 없앤 뒤 OnvifManager(검색 스레드가 mgr 를 쓴다), 그다음 Database.
- 이 카드 밖 파일을 고칠 필요는 없었다.

## 검증(이 세션에서 돌린 명령과 결과)
- 샘플 XML: 생성 뒤 `python -I -c "import xml.dom.minidom …"` 로 49개 모두 파싱 성공. 기대값 Digest 는 Python hashlib 으로 따로 계산(`AtYMdWClJo7PIuTpqmhmEEoEZyc=` · `gD0z7KzEIH7VDmuK4mrWy8QfPF0=`).
- `cmake --build build/check --config Release --target nvrsrv_onvif_test` → 경고 0.
- `build/check/bin/Release/nvrsrv_onvif_test.exe` → `[  PASSED  ] 31 tests.`
  - 처음 실행에서 2개 실패: ① 스냅숏 URI 포트를 바꾸지 않음 → 규칙을 "카메라가 알린 device host:port 와 같으면 포트도"로 고침(DECISIONS 2) ② 시험이 core 라우트의 login 을 썼음 → `AuthService::login` 으로 토큰을 직접 얻게 고침.
- 전체 검사: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 180`(DISABLED 보조 2개는 Not Run, 이전부터), 빌드 로그 `warning C` 0건.
- 병렬: `ctest --test-dir build/check -C Release -R "Onvif|ApiTest|DatabaseTest" -j 8` → `100% tests passed, 0 tests failed out of 48`.

## 시험 목록(`nvrsrv_onvif_test`)
- OnvifSoap: Digest 기준값 2개 · 봉투 요소/네임스페이스 · Created 오프셋 · Fault(1.2/1.1) · URL · HTTP Digest 재시도(요청 2번, 두 번째는 보안 헤더 없음) · 연결 실패.
- OnvifParsers: 3사 샘플로 시각 · 장치 정보 · 호스트 이름 · 인터페이스 · 스코프/프로파일 · GetServices · GetCapabilities · Media2 · Media1 · Stream/Snapshot URI · 인코더 옵션(Media2/Media1) · PTZ · Imaging · 이벤트 토픽 · DeviceIO.
- OnvifDiscovery: Probe 형식 · ProbeMatch(Hikvision · Axis) · 아닌 메시지 · 실제 멀티캐스트 1.5초.
- OnvifSelectProfiles: 동률 H.265 우선 · 1280 이하 최대 · 없으면 녹화와 같음.
- OnvifProbeTest(가짜 장치 — WS-Security Digest 와 Created 를 장치 시각으로 검사): probeCamera 저장 · 자동 선택 · 틀린 비밀번호 failed · 재시작(DB 닫고 열기) 뒤 startupCheck 가 이미 조사한 장치에 요청하지 않고 probe_state 빈 카메라만, onvif_url 없는 카메라는 조사 안 함 · REST 라우트.
