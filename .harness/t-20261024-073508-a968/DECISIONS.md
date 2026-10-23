# c09 결정 기록(N1 · N2 · S6)

## 1. RtpClock 의 "RTP 경과와 수신 경과가 2초 넘게 어긋남"을 무엇으로 재나
- options: ① 앵커 기준 d = 벽시계 수신 − (앵커 + RTP 경과) 하나로 드리프트와 불연속을 함께 본다 ② 드리프트(slew)는 PRD 식대로 벽시계 d 의 10초 창 최솟값으로, 불연속은 앞 프레임과의 RTP 경과 − 단조 시계 수신 경과(> 2초 · 역행) + "10초 창 내내 2초 넘게 늦음"으로 본다
- chosen: ②
- why: ①은 카메라 수정 발진기 100 ppm 이 5.5시간이면 2초가 되어 거짓 불연속을 내고, 서버 시계 보정(벽시계 계단)도 불연속으로 본다. ②는 RTP 점프(앞으로) · 역행 · 카메라 재시작을 곧바로 잡고, TCP 지연 몰림(늦게 받은 프레임 묶음)은 불연속으로 보지 않으며, 서버 시계를 고쳐도 세션 안에서는 slew(1 ms/초)로 천천히 따라간다.
- effect: `apps/nvr-server/src/rtsp/rtcp.cpp` `RtpClock::map` 한 곳. PRD R2.4 의 문장을 그대로 두어도 되지만 해석을 적어 두면 좋다 — "PRD 변경 필요(명확화): R2.4 불연속 · '수신 경과'는 서버 단조 시계로 잰다, 벽시계 계단은 slew 로 따라간다".

## 2. 새 세션 · 재앵커 때 앞 시각보다 이른 앵커를 어떻게 잇나
- options: ① 세션 안에서만 단조 ② 같은 채널의 앞 세션 마지막 ts 를 `RtspOptions::last_ts_us` 로 넘겨 새 세션 첫 앵커도 그 뒤에 둔다
- chosen: ② — 앵커가 마지막 ts 이하이면 `마지막 + 마지막 프레임 간격`(모르면 1 ms)으로 이어 가고 `clock_unsynced` 를 세운 채 slew 로 서버 시각을 따라잡는다(따라잡으면 내린다).
- why: PRD R2.4 "카메라 · 스트림마다 기록하는 ts_us 는 강하게 증가" — 재연결 사이 서버 시계가 뒤로 가도 지켜야 한다. ingest 의 Channel 이 마지막 비디오 ts 를 들고 있다가 넘긴다.
- effect: Recorder 쪽 단조 검사(S5 · c-기록 카드)와 겹쳐도 해가 없다. 앞 세션 값을 넘기지 않으면(0) 세션 안 단조만 지킨다.

## 3. 오디오를 어떤 전송 · 형태로 내나
- options: ① TCP · UDP 모두 ② TCP interleaved 에서만(채널 2-3), UDP 는 오디오 SETUP 을 하지 않는다
- chosen: ② · 오디오 프레임은 비디오와 같은 on_frame/on_shared_frame 콜백으로 `Track::Audio`(AAC 는 RFC 3640 AU 헤더를 벗긴 AAC 프레임 하나씩, G.711 은 페이로드 그대로), 첫 비디오 키프레임 뒤부터 낸다.
- why: UDP 는 짝수 포트 쌍 · 수신 루프를 하나 더 둬야 하는데 기본 전송은 TCP 이고 `want_audio` 를 켜는 것은 N6 이다. 소비자(Recorder · LiveHub)는 첫 프레임이 비디오 키프레임이라고 기대한다.
- effect: UDP 오디오가 필요하면 `rtsp_client.cpp` `wantAudio()` 의 `opts_.tcp` 조건을 지우고 오디오용 `openUdp` · `receiveUdp` 를 더한다.

## 4. 연달아 보낸 PLAY 가 실패했을 때 "차례 경로"를 어디서 하나
- options: ① 같은 연결에서 TEARDOWN 뒤 다시 ② 새 TCP 연결(새 세션)에서 SETUP → 응답 → SETUP(audio) → 응답 → PLAY
- chosen: ② (기존 fast_start SETUP 4xx 되돌림과 같은 `reconnect` 를 쓴다)
- why: 파이프라이닝을 감당하지 못한 서버의 세션 상태를 믿을 수 없다. 새 연결이 가장 단순하고 확실하다.
- effect: 캐시 `setup_pipelining=false` 는 그 뒤 STREAMING 때 저장된다.

## 5. stale_cache 를 누가 되돌리나
- options: ① 모든 런타임 검사를 RtspClient 안에서 새 연결로 되돌림 ② fast_start SETUP 4xx 는 지금처럼 RtspClient 안에서 되돌리고(기존 시험), PLAY 뒤 검사(첫 RTP NAL · 첫 키프레임 마감)는 `failure_class = "stale_cache"` 로 시도를 끝내고 ingest 가 캐시 SDP 를 지운 뒤 백오프 없이 다시 연다
- chosen: ②
- why: PLAY 뒤에는 디패킷화 · 시계 · 단계가 이미 진행돼 클라이언트 안에서 되돌리기 복잡하다. PRD R3.3 은 stale_cache 를 FAILED 원인으로 두고 "캐시 SDP 를 지우고 곧바로 일반 경로로"라고 한다.
- effect: `camera_session_manager.cpp` `onClosed`. 다른 소비자가 RtspClient 를 직접 쓰면 stale_cache 를 받고 캐시 없이 다시 열어야 한다.

## 6. 바뀐 캐시를 ingest 에 어떻게 알리나
- options: ① 지금처럼 STREAMING 뒤 첫 프레임에서 `cache()` 를 한 번 가져감 ② `RtspClient::on_cache(json)` 콜백
- chosen: ②
- why: 캐시가 STREAMING 뒤에도 바뀐다(두 번째 키프레임의 `gop_ms`, 대역 내 SPS 변경 때 "캐시 갱신"). 프레임마다 확인하면 프레임 경로가 잠금을 잡는다.
- effect: `RtspClient` 에 `on_cache` · `on_clock_skew` 콜백과 `RtspOptions::want_audio` · `last_ts_us`, `Stats::clock_skew_ms` 를 더했다(옛 API 는 그대로 — 호출부 수정 불필요). ingest 의 `cache_pending` 은 지웠다.

## 7. SDP 무효화(invalidateSdp)를 OnvifManager 에서 어떻게 ingest 로 전하나
- options: ① onvif 가 ingest 를 직접 부름 ② 두 곳에 `invalidateSdp` 를 두고 DB(cameras.rtsp_cache)로 전한다 — `OnvifManager::invalidateSdp`(DB) · 재조사 뒤 스스로 부름, `CameraSessionManager::invalidateSdp`(메모리 + DB), ingest `configureLocked` 는 DB 캐시에 sdp 가 없어졌으면 메모리 캐시에서도 지운다(cameras 변경 → reconcile)
- chosen: ②
- why: nvrsrv_onvif 는 nvrsrv_ingest 를 링크하지 않고(`src/onvif/CMakeLists.txt` 는 소유 밖), 서버 배선(`app/server.cpp`)도 소유 밖이다. 카메라 행이 바뀌면 서버는 이미 `setRecordingAllowed` → `reconcile` 을 부른다.
- effect: `Set*Configuration` 을 부르는 코드는 아직 없다 — 그것을 만드는 카드가 호출 뒤 `OnvifManager::invalidateSdp`(또는 서버에서 `CameraSessionManager::invalidateSdp`)를 부른다. 주소 · 계정 · 전송 · 프로파일 토큰 변경은 기존대로 URL 등이 바뀌면 캐시 전체를 버린다.

## 8. time_offset_ms 재측정(R5.2)을 어디에 · 언제
- options: ① 서버 주 루프가 부름(c25) ② OnvifManager 가 `startupCheck` 처음 부를 때 1시간 주기 스레드를 띄우고 `refreshTimeOffsets` 를 부름. 인증 실패 때는 `measureTimeOffset(id)` 를 SOAP 호출부가 부름
- chosen: ② — 값은 `cameras.time_offset_ms` 에 둔다(값이 바뀔 때만 쓴다). 왕복 시간의 절반을 반영한다.
- why: server.cpp 는 소유 밖이고 startupCheck 는 이미 active 노드에서만 불린다. 지금 SOAP 를 인증해 부르는 것은 조사(probe)뿐이고 조사는 1단계에서 시각부터 잰다 — 인증 실패 재측정의 훅은 measureTimeOffset 이다(이벤트 · PTZ 를 만드는 카드가 부른다).
- effect: PRD 는 노드 로컬 `camera_runtime` 에 두라고 한다 — DB 스키마는 소유 밖이라 기존 열을 썼다. db 카드가 camera_runtime 을 만들면 `onvif_manager.cpp` `measureTimeOffset` 의 `updateFields` 한 줄만 옮기면 된다.

## 9. ClockMonitor — 서버가 없을 때 · 이벤트 · 위치
- options: 설정 `time.ntp_servers` 가 비면 ① unsynced ② synced 로 두고 재지 않음
- chosen: ② (`source` 는 ""). 이벤트는 `on_unsynced(json{offset_ms, source})` 콜백(true → false 로 바뀔 때 한 번), 프레임 표시는 `synced()` 조회. 모듈은 카드 목표대로 `apps/nvr-server/src/clock/`(nvrsrv_clock).
- why: 설정이 없는 개발 · 시험 환경에서 모든 레코드에 CLOCK_UNSYNCED 가 붙으면 안 된다. OS NTP 가 시계를 맞추고 ClockMonitor 는 오차만 잰다(R2.4).
- effect: c25 가 배선한다 — `ClockMonitorOptions{cfg.time.ntp_servers}` 로 만들고 `on_unsynced` → `system.clock_unsynced`(심각) 이벤트, `/system/health` 의 `clock` = `status()`, 녹화 쪽 `Frame::clock_unsynced |= !monitor.synced()`. PRD 변경 필요: R11/모듈 표(`record/` 에 ClockMonitor) — 실제 위치는 `clock/`.

## 10. camera.clock_skew 이벤트
- options: ① SR 마다 ② |skew| 가 2초를 넘게 될 때마다 한 번(다시 2초 안으로 들어오면 다시 무장)
- chosen: ② — RtspClient `on_clock_skew(skew_ms)` → ingest 가 `camera.clock_skew`(severity 2, `{ch, skew_ms}`). `clock_skew_ms` 는 diagnostics 의 stats 에도 낸다. skew 표본은 SR 이 올 때(카메라 시각 − 그 RTP 의 ts), 1분 창 중앙값.
- why: SR 은 보통 5초마다 온다 — 표본을 프레임마다 만들 필요가 없다.
- effect: PRD 이벤트 표에는 `camera.clock_skew` 행이 없어 심각도를 "경고"(2, camera.offline 과 같은 값)로 정했다. PRD 변경 필요: 이벤트 표에 `camera.clock_skew`(카메라 · 경고 · skew_ms) 행. 다른 값이 정해지면 ingest 한 줄을 고친다.
