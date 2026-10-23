# DECISIONS — c6 ONVIF

## 1. WS-Discovery Probe 에 Types 를 어떻게 싣는가
- options: ① 한 Probe 에 `dn:NetworkVideoTransmitter tds:Device` 를 함께 ② Types 마다 Probe 를 따로
- chosen: ② — 라운드마다 Probe 2개(각각 다른 MessageID), 1초 간격 2라운드, 결과는 EPR(없으면 IP)로 합친다
- why: WS-Discovery 는 Types 목록을 "모두 가진 장치"로 맞추므로 ①은 둘 중 하나만 알리는 장치를 놓친다
- effect: 멀티캐스트 패킷이 2배(4개). 바꾸려면 `discovery.h` 의 `kProbeTypes` 와 `discover()` 의 probes 만드는 곳을 고친다

## 2. 카메라가 알려 준 주소(XAddr · RTSP · 스냅샷)의 host 를 바꾸는가
- options: ① 받은 그대로 저장 ② 실제로 닿은 device_service 의 host 로 바꾼다
- chosen: ② — host 는 늘 바꾸고, 카메라가 스스로 알린 device 주소와 host:port 가 같은 주소(같은 HTTP 서버의 서비스 · 스냅샷)는 포트도 바꾼다. RTSP(554 등 다른 포트)는 포트를 그대로 둔다
- why: NAT · 다중 NIC 카메라는 내부 IP 를 알려 주는 일이 흔하고, 고정 샘플 XML(192.168.x.x)을 가짜 장치로 그대로 쓸 수 있다
- effect: `services` · `media_profiles[].rtsp_uri/snapshot_uri` 가 등록한 host 기준이다. 되돌리려면 `probe.cpp` 의 `onDevice()` 가 url 을 그대로 돌려주게 한다

## 3. probe_state(ok|partial|failed) 판정
- options: 여러 기준(장치 정보 실패 = failed, 하나라도 실패 = failed …)
- chosen: 4단계(미디어 — RTSP 주소를 하나 이상 얻음)가 실패하면 failed, 그 밖에 failed 단계가 있으면 partial, 아니면 ok. 서비스가 없어 건너뛴 단계(skipped)는 실패로 보지 않는다. 장치에 연결조차 안 되면(HTTP 상태 0) 2단계 뒤를 부르지 않고 모두 failed 로 둔다
- why: 녹화 · 라이브에 필요한 것은 프로파일과 RTSP 주소이고, PTZ · DeviceIO 가 없는 카메라는 정상이다
- effect: `probe.cpp` 의 `Prober::run()` 끝 한 줄에서 바꾼다

## 4. startupCheck 를 동기로 할지
- options: ① 카메라마다 차례로 기다림 ② 카메라마다 probeAsync(스레드)로 띄우고 바로 돌아옴
- chosen: ② — 진행은 probeProgress 로 본다. OnvifManager 소멸자가 돌던 조사를 기다린다(join)
- why: 연결이 안 되는 카메라는 호출마다 5초 시간 제한이 걸려 서버 시작을 붙잡는다
- effect: 시험은 probeProgress 가 done 이 될 때까지 기다린다. 동기로 바꾸려면 `startupCheck()` 에서 probeCamera 를 부르면 된다

## 5. POST /api/v1/discovery/scan 의 ranges(대역 스캔)
- options: ① PRD R5.1 의 IP 대역 HTTP 80/8080 스캔까지 ② 멀티캐스트 Probe 만
- chosen: ② — `ranges` 는 받아도 무시한다. 결과 장치마다 같은 EPR 또는 host 로 등록된 카메라 id 를 `camera_id` 로 붙인다(R5.1 "이미 등록된 카메라 표시")
- why: 이 카드의 목표 문장은 멀티캐스트 송수신만 요구한다. 범위를 넓히지 않았다
- effect: 대역 스캔은 `OnvifManager::discover`(계약 밖 공개 메서드)에 더하면 같은 결과 목록으로 나온다

## 6. 등록 여부 표시를 위해 OnvifManager 에 공개 메서드를 더함
- options: ① registerRoutes 가 DB 를 따로 받는다(시그니처 변경) ② OnvifManager 에 `discover(timeout_ms)` 를 더한다
- chosen: ② — 계약 시그니처(`registerRoutes(api::ApiServer&, OnvifManager&)`)를 지키려고 계약 밖 메서드로 더했다(헤더에 "계약 밖" 표시)
- why: 계약을 바꾸지 않고 cameras 와 비교할 수 있다
- effect: 없애려면 라우트에서 `onvif::discover()` 를 바로 부르고 camera_id 를 빼면 된다

## 7. WS-Security 실패 판정과 HTTP Digest 재시도
- options: 401 만 실패로 볼지, Fault 내용까지 볼지
- chosen: HTTP 401 · 403 이거나 Fault 의 code/subcode/reason 에 NotAuthorized · FailedAuthentication · InvalidSecurity 류가 있으면 실패로 보고, 보안 헤더를 뺀 봉투로 다시 보낸다. 첫 응답에 Digest 도전이 있으면 바로 그것으로, 없으면 한 번 더 보내 401 도전을 받아 Digest(MD5, qop=auth 또는 없음)로 보낸다
- why: Hikvision 은 400 + ter:NotAuthorized, 다른 카메라는 401 이나 500 Fault 로 거절한다. ActionNotSupported 같은 Fault 는 인증 문제가 아니므로 다시 보내지 않는다
- effect: `soap.cpp` 의 `authRejected()` 한 곳

## 8. 조사 결과로 어떤 열을 저장하는가
- options: ① 목표에 적힌 열만 ② onvif_url · endpoint_ref 도 채움
- chosen: ① — vendor · model · firmware · serial · hardware_id · mac · onvif_profiles · services · capabilities · media_profiles · record_profile · live_profile · time_offset_ms · probe_state · probed_us. 호스트 이름 · 인터페이스 · 스코프 · 서비스 버전 · 서비스 기능은 capabilities 안(device · services)에 둔다
- why: onvif_url 을 채우면 "onvif_url 이 있는 카메라만 시작 때 조사" 규칙의 뜻이 바뀐다
- effect: 더 저장하려면 `probe.cpp` 의 out_ 에 열 이름으로 넣으면 updateFields 가 그대로 쓴다

## 9. 라우트의 응답 방식과 감사 로그
- options: discovery/probe 를 작업(폴링)으로 ② 동기 응답
- chosen: discovery/probe 는 동기(조사 결과 JSON 을 바로 200), cameras/:id/probe 는 202 + 진행 JSON(폴링은 GET). registerRoutes 는 AuditLog 를 받지 않아 감사 로그를 남기지 않는다
- why: 계약 시그니처에 감사 로그가 없다. 등록 전 조사는 저장이 없어 감사 대상도 아니다
- effect: 감사가 필요하면 registerRoutes 에 AuditLog 를 넘기도록 계약을 바꿔야 한다(c10 · 계약 소유자 판단)
