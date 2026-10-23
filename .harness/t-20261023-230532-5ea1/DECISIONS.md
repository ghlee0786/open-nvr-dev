# 분기점 기록 — c8 (LiveHub · 재생 엔진 · Media 서버 · 재생 REST)

## 1. LiveHub 의 전달 스레드 모양
- options: (a) 수집 스레드(onFrame)에서 바로 Consumer 호출 (b) 허브 전달 스레드 하나 (c) 구독자마다 전달 스레드 하나
- chosen: (c) 구독자마다 스레드 + 채널별 링 버퍼 · 구독자별 커서
- why: 느린 소비자가 수집 · 녹화 경로나 다른 구독자를 막지 않아야 한다(PRD R3.4 4, 시험 조건). (a)(b) 는 한 소비자가 멈추면 모두 멈춘다.
- effect: 시청자 수만큼 스레드가 생긴다(64채널 × 수 명이면 수백 개). 많아지면 `LiveHub::run` 을 스레드 풀 + 구독자별 strand 로 바꾸면 되고 공개 API 는 그대로다.

## 2. "1초 넘게 밀림" 을 무엇으로 재나
- options: (a) 프레임 ts 차이(최신 − 커서) (b) 허브 도착 시각부터 잰 대기 시간, 단 구독 직후 GOP 캐시는 구독 시각부터
- chosen: (b)
- why: (a) 로 재면 GOP 가 1초보다 긴 카메라에서 새 구독자의 GOP 캐시가 곧바로 "밀림" 으로 버려져 GOP 캐시의 목적(즉시 시작)이 깨진다.
- effect: `live_hub.cpp` 의 `kMaxLag` · `lag` 계산 한 곳.

## 3. 녹화 공백에서 재생 시계를 기다리게 할지
- options: (a) 실제 공백 길이만큼 기다림 (b) 모든 카메라가 공백이면 시계를 다음 녹화로 옮김(하나라도 재생 중이면 그대로)
- chosen: (b)
- why: 단일 카메라 재생에서 몇 분 공백을 화면 없이 기다리는 것은 NVR 관례에 맞지 않고, 여러 대일 때는 한 시계를 지켜야 한다(R4 동기 재생).
- effect: `PlaybackSession::run` 의 `!active` 분기. GAP 메시지는 두 경우 모두 그대로 보낸다.

## 4. GAP 으로 볼 간격
- options: 프레임 간격보다 큰 모든 틈 / spans 와 같은 2초
- chosen: 2초 이상(spans 병합 기준과 같음)
- why: 타임라인에 공백으로 보이는 곳과 GAP 이 일치해야 클라이언트 표시가 어긋나지 않는다.
- effect: `playback_session.cpp` 의 `kGapUs`.

## 5. 재생 하한(재생 시간 제한) 근처의 IDR
- options: (a) 요청 시각 앞 IDR 이 하한보다 이르면 그대로 보내고 display_from_us 로 숨김 (b) 하한보다 이른 프레임은 절대 보내지 않음(하한 뒤 첫 IDR 부터)
- chosen: (b)
- why: 재생 제한은 보안 기능이다. (a) 는 수정된 클라이언트가 최대 1 GOP 를 볼 수 있다.
- effect: 하한 바로 뒤로 seek 하면 다음 IDR 까지 화면이 늦게 뜬다. `CameraReader::reset` · fill 함수들의 `floor_` 비교.

## 6. 역재생(−1·−2·−4) GOP 를 보내는 때
- options: GOP 마지막 프레임 시각에 / 한 GOP 길이만큼 앞서
- chosen: 한 GOP 길이만큼 앞서(`due = last + (last − first)`)
- why: 클라이언트는 GOP 를 다 디코딩해야 거꾸로 보여 줄 수 있으므로, 앞 GOP 를 다 보여 주기 전에 받아야 끊기지 않는다.
- effect: `fillReverseGop` 의 `due` 한 줄.

## 7. 타임라인의 events 표시 · 이벤트 검색과 재생 제한
- options: 타임라인 events 에 EVENT 권한도 요구 / PLAYBACK 만으로 표시. 이벤트 검색도 재생 제한으로 자름 / 자르지 않음
- chosen: 타임라인 events 는 PLAYBACK 카메라에 대해 (재생 제한으로 자른 구간 안에서) 보여 준다. 이벤트 검색(/events)은 EVENT 권한으로만 거르고 재생 제한으로 자르지 않는다.
- why: 계약은 타임라인을 PLAYBACK, 이벤트 검색을 EVENT 로 정했고, "재생 제한 이전 구간은 잘라 낸다" 는 녹화(타임라인 · 달력)에 대한 것이다.
- effect: `routes.cpp` 의 `timeline` · `events`. 바꾸려면 카메라 권한 비트 검사 한 줄씩.

## 8. /events 에서 cameras 를 주지 않았을 때의 카메라 목록
- options: (a) nvr.db cameras 를 읽음(계약 시그니처에 Database 가 없음) (b) recindex events 의 DISTINCT camera_id 를 권한으로 거름
- chosen: (b). cameras 를 명시했는데 모두 권한 밖이면 403, 명시하지 않았고 권한 있는 카메라가 없으면 빈 목록 200.
- why: `registerRoutes(ApiServer&, RecIndex&, PermissionEvaluator&)` 시그니처(계약 8)를 지키면서 커서 · limit 의미를 그대로 쓰려면 질의 전에 카메라 목록을 넣어야 한다.
- effect: `routes.cpp` 의 `column()` 이 R2.3 스키마(계약)에 직접 읽기 질의를 한다(이벤트 id → camera_id 도). RecIndex 가 FULLMUTEX 로 열려 있어 같은 연결을 써도 안전하다. **바꿀 곳(다른 카드 소유)**: `libs/nvrstore` 의 RecIndex 에 `eventById` · `eventCameras` 를 더하면 이 직접 질의를 지울 수 있다.

## 9. 확인(ack)의 acked_by
- options: user_id / username
- chosen: username
- why: 이벤트 목록에서 사람이 읽는 값이고, 감사 로그에는 둘 다 남는다.
- effect: `routes.cpp` 의 `ack` 한 줄.

## 10. Media 에서 없는 카메라
- options: not_found / forbidden
- chosen: forbidden
- why: MediaDeps 에 Database 가 없어 없는 카메라와 권한 없는 카메라를 가를 수 없고(cameraPerms 가 둘 다 0), 존재 여부를 흘리지 않는 쪽이 안전하다.
- effect: `media_server.cpp` 의 `openLive` · `openPlayback`.

## 11. 재생으로 보내는 트랙
- options: 모든 FRAME 레코드 / 비디오 트랙만
- chosen: 비디오 트랙만
- why: R13 FRAME 에 트랙 구분이 없어 한 stream_id 에 오디오를 섞으면 클라이언트 디코더가 혼동한다. 1단계 녹화는 record_audio=false 가 기본이다.
- effect: `CameraReader` 의 `r.track == nvr::Track::Video` 검사.

## 12. 재생 감사 로그
- options: Media 서버에서 재생 시작을 감사 로그에 남김 / 남기지 않음
- chosen: 남기지 않음
- why: 계약 8 의 MediaDeps 에 AuditLog 가 없다(계약 시그니처를 바꿀 수 없다).
- effect: R8.5 "재생" 감사가 필요하면 MediaDeps 에 `auth::AuditLog*` 를 더하는 계약 변경이 필요하다(c10 · 계약 소유자).

## 13. 합성 녹화의 rec_files.path
- options: file_id 를 미리 짐작 / 행을 만든 뒤 path 를 직접 UPDATE
- chosen: 행을 만든 뒤 시험 코드에서 UPDATE
- why: `RecIndex::createFile` 이 path 를 받아야 id 를 주는데 경로는 id 로 정해진다(recFilePath). RecIndex 에 path 를 고치는 메서드가 없다.
- effect: 시험(`tests/playback/synth.cpp`)만의 일이다. Recorder(c7)도 같은 문제를 만나므로 nvrstore 에 `updateFilePath` 를 더하는 것을 권한다(다른 카드 소유).

# 추가 지시(R18 · R19.5 · R19.9 · R20) 반영 때의 분기점

## 14. FRAME 헤더 확장(rx_us · tx_us)을 어디에 어떻게 싣나
- options: (a) nvrcore `encodeFrame/decodeFrame`(c2 소유)의 16B 메타를 32B 로 늘림 (b) 메시지 헤더 flags bit0 을 "시각 확장 있음" 으로 쓰고, payload 의 16B 메타 바로 뒤에 i64 rx_us · i64 tx_us 를 둠
- chosen: (b) — 아키텍처 설명서의 바이트 그림(ts_us · frame_flags·codec · rx_us·tx_us · 프레임)과 같은 순서이고, 기존 계약(헤더 16B · 메시지 타입 · 16B 메타)은 그대로다. 라이브 FRAME 에만 싣고 재생 FRAME 은 그대로다.
- why: 다른 카드 소유 파일을 고치지 않고, flags 가 0 인 메시지를 읽는 기존 디코더와도 맞는다. 클라이언트는 `media::decodeFrameMessage` 로 나눈다.
- effect: `media_server.h` 의 `kMsgFlagFrameTimes` · `decodeFrameMessage`. tx_us 는 io 스레드가 `async_write` 직전에 메시지 안(40번째 바이트)을 덮어쓴다. **바꿀 곳(다른 카드 소유)**: PRD R13 표와 nvrcore `media_protocol.h` 에 이 확장을 정식으로 적으면 이 도우미를 nvrcore 로 옮길 수 있다.

## 15. rx_us 의 기준점
- options: RTP 마지막 패킷 수신(ingest) / LiveHub 도착(onFrame)
- chosen: LiveHub 도착 시각(UTC)
- why: 계약의 `nvr::Frame` 에 수신 시각 필드가 없고(c2 소유), ingest 는 AU 완성 즉시 onFrame 을 부르므로 차이는 그 함수 호출뿐이다.
- effect: 기록하는 "서버 내부 지연" 은 허브 도착 → 소켓 송신이다. Frame 에 rx_us 가 생기면 `LiveHub::onFrame` 한 줄을 바꾼다.

## 16. "큐 · 타이머 없이 즉시 팬아웃" 의 구현
- options: (a) onFrame(수집 스레드) 안에서 모든 Consumer 를 직접 부름 (b) 구독자별 전달 스레드를 조건 변수로 바로 깨움(배치 · 타이머 없음)
- chosen: (b) 를 유지
- why: (a) 는 느린 소비자 하나가 수집 · 다른 시청자를 막는다(PRD R3.4 4 · 기존 시험). (b) 는 대기 시간이 스레드 깨우기 한 번(시험에서 p50 81 µs, p99 약 2 ms)이라 R18 목표(p99 < 15 ms) 안이다. scatter/gather 송신(R18 2)은 하지 않았다 — 지금은 메시지를 한 번 복사해 만든다.
- effect: 지연이 문제가 되면 `LiveHub::onFrame` 에서 "따라잡은 구독자" 에게만 바로 부르는 경로를 더한다.

## 17. 300 ms 분량을 무엇으로 재나
- options: 큐에 든 프레임 ts 차이 / 보내지 못한 가장 오래된 라이브 프레임을 큐에 넣은 뒤 지난 시간
- chosen: 큐에 넣은 뒤 지난 시간(steady) > 300 ms 면 Consumer 가 false → 다음 IDR 까지 건너뜀. 2MB 상한(R13)도 그대로 둔다.
- why: ts 나 rx 로 재면 구독 직후 GOP 캐시(오래된 프레임)가 한꺼번에 들어갈 때 곧바로 "밀림" 이 되어 캐시가 버려진다.
- effect: `media_server.cpp` 의 `kMaxLiveBacklogUs` · `liveBacklogged`.

## 18. catch_up 을 어느 프레임에 다나
- options: 캐시의 모든 프레임 / 캐시의 마지막 프레임을 뺀 나머지
- chosen: 마지막 프레임을 뺀 나머지(구독 때 링의 마지막 seq 보다 앞선 것)
- why: 마지막 캐시 프레임까지 숨기면 첫 화면이 다음 프레임이 올 때까지 늦어진다(R18 라이브 시작 < 300 ms).
- effect: `LiveHub::subscribeDelivery` 의 `catch_up_until`.

## 19. 미디어 티켓의 ops · 시각 형식
- options: ops 를 문자열 배열(["live"]) / 카메라 권한 비트. exp 를 초 / 마이크로초
- chosen: ops = R8.2 권한 비트(LIVE=1 · PLAYBACK=2), from · to · exp = UTC 마이크로초. base64url 은 채움 없음(RFC 4648 §5). 서명 비교는 상수 시간.
- why: 시스템 전체가 `*_us` 정수를 쓰고(공통 계약), 권한 판정이 비트로 이어진다.
- effect: `media/ticket.cpp`. 확장 때 다른 노드와 형식을 맞춰야 하므로 PRD R19.5 에 적어 두기를 권한다(다른 카드 소유).

## 20. 티켓으로 연 세션의 범위
- options: 티켓 하나로 여러 카메라 / 티켓의 cam 하나만
- chosen: HELLO 에 받은 티켓 하나가 연결 전체의 권한이다 — OPEN_LIVE · OPEN_PLAYBACK 은 그 cam 이고 ops 에 해당 비트가 있을 때만, 재생 시작 · seek 는 [from, to] 안일 때만(밖이면 playback_limit). 재생은 to 에 닿으면 GAP(null) + EOS 로 끝낸다(`PlaybackSession::Options::ceil_us`). 티켓 사용자(u)가 지금도 있는지는 보지 않는다(R19.5: 서명만 확인). revoke{user} 는 범위 밖이다.
- why: 티켓 형식이 카메라 하나(cam)이고, 노드는 관리 서버에 묻지 않는다.
- effect: 여러 카메라를 동기 재생하려면 토큰 경로를 쓰거나 카메라마다 연결을 연다. 여러 티켓을 받으려면 HELLO 뒤 티켓 추가 메시지가 필요하다(프로토콜 변경).

## 21. media-endpoint 의 기본 구간과 MediaDeps 확장
- options: from/to 가 없을 때 거절 / 기본값. 티켓 키 · 사다리를 MediaServer 에 넘기는 방법: 생성자 바꿈 / 설정자 / MediaDeps 에 기본값 있는 포인터 필드 추가
- chosen: playback 의 from 기본 0(제한 하한으로 올림), to 기본 INT64_MAX. 구간 전체가 하한 이전이면 403 playback_limit. live 는 endpoints 의 from_us · to_us 가 null, 티켓 from · to 는 0. `MediaDeps` 끝에 `ITicketKeys* tickets = nullptr` · `live::ILadderSource* ladder = nullptr` 를 더했다(계약의 5개 필드 집합 초기화는 그대로 된다). REST 는 `media::registerEndpointRoutes(api, perms, keys, {media_url, node_id})`.
- why: 계약 시그니처를 깨지 않고 나중에 바꾸기 쉽다. ticket_key 는 `ITicketKeys` 뒤에 두고 1단계 구현 `DbTicketKeys`(nvr.db 노드 로컬 값에 ISecretBox 로 감싸 둠, 없으면 kc_random 32B) · `StaticTicketKeys` 를 둔다.
- effect: c10 이 `DbTicketKeys` · `DbLadderSource` 를 만들어 MediaDeps 에 넣고 `registerEndpointRoutes` 를 불러야 한다. 매일 교체 · 관리 배포는 확장 때.

## 22. 스트림 사다리의 프로파일 ↔ LiveHub 채널
- options: ILiveChannelControl 에 프로파일 문자열 메서드를 더함(c2 소유 인터페이스 변경) / 프로파일을 stream 번호로 대응
- chosen: record_profile → 0, live_profile → 1, 그 밖 → 2 + media_profiles 안 위치. `live::streamForProfile` · `profileForStream` 을 내보내 ingest(c7)가 `acquireLive(camera, stream)` 의 stream 을 프로파일로 되돌린다. 사다리는 H.264/H.265 프로파일만 높이 순. max_sessions 는 `cameras.capabilities.max_sessions`(없으면 3, 녹화 채널 포함).
- why: 공용 인터페이스(IFrameSink · ILiveChannelControl)를 바꾸지 않고 (카메라, 프로파일)마다 채널 하나를 공유한다.
- effect: `live/ladder.{h,cpp}`. media_profiles 순서가 바뀌면 stream 번호도 바뀐다 — 열린 채널이 있을 때 프로파일 목록을 고치는 경우 c7 이 채널을 다시 열어야 한다.

## 23. 세션 한도에 걸렸을 때 "가장 가까운 단계"
- options: 높이 차이가 가장 작은 것 / 타일보다 큰 것 우선
- chosen: 열린 단계(녹화 채널 포함) 가운데 높이 차이가 가장 작은 것, 같으면 큰 쪽. 고른 단계가 이미 열려 있으면 한도와 상관없이 준다. 히스테리시스(20%) · 0.5초 디바운스는 클라이언트가 다시 요청하는 쪽의 일로 보고 서버에는 두지 않았다. STREAM_INFO 의 width · height 는 고른 단계 값이다.
- why: 지시 문구 그대로이고, 서버는 타일별 이전 상태를 갖지 않는다.
- effect: `live::pickStep` 한 함수.

## 24. 서버 내부 지연 p99 시험의 경계
- options: p99 < 15 ms 로 실패 판정 / 기록하고 넉넉한 회귀 경계(100 ms)
- chosen: 기록(RecordProperty · 출력 · `MediaServer::liveLatency()`) + 100 ms 경계. 이 세션 측정값: p50 81 µs, p99 2.0 ms.
- why: 합성 프레임 시험은 병렬 ctest 부하에서 스케줄링 잡음이 크다. R18 의 실패 기준 시험은 mediamtx 시험 카메라로 재는 통합 시험이라 이 카드 범위 밖이다.
- effect: `LiveLatencyP99IsRecorded` 의 `EXPECT_LT` 한 줄.
