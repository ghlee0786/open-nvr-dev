# c8 — LiveHub · 재생 엔진 · Media 서버 · 타임라인/달력/이벤트 REST

## 목표
`apps/nvr-server/src/live`(nvrsrv_live) · `src/playback`(nvrsrv_playback) · `src/media`(nvrsrv_media) 를 계약 8 과 PRD R3.4(3·4) · R4 · R12 · R13 대로 만들고,
`tests/live` · `tests/playback` · `tests/media` 에서 카메라 없이 합성 녹화로 시험한다. 기준: `scripts/check.ps1` 통과.

계약 원문은 factory 실행 정보(`D:/workspace_cpp/nvr/.git/harness/factory/f-20261023-213639-5880/run.json` 의 `plan.contracts`)에 있다 — 작업 지시에는 계약 2 중간에서 잘려 들어왔다.

## 진행
- [x] `src/live` — `live::LiveHub`(IFrameSink): 카메라×stream 마다 링 버퍼 · 마지막 GOP 캐시 · StreamParams, 구독자마다 커서와 전달 스레드. 1초 넘게 밀리거나 Consumer 가 false 면 다음 IDR 까지 건너뜀. 첫 구독 acquireLive · 마지막 해제 releaseLive. Consumer 안에서 unsubscribe 해도 된다.
- [x] `src/playback/playback_session.*` — `playback::PlaybackSession`(카메라 1~16, 서버 시계 하나, 자체 스레드) + 카메라별 `CameraReader`.
  - 읽기: `RecIndex::segmentAtOrBefore/nextSegment/prevSegment` · `segments.keyframes` · `fileById` → `BlockReader::peekHeader` 의 key_id → `KeyRing::byId` → `BlockReader`. SEG_BEGIN JSON 으로 STREAM_INFO(codec · width · height · extradata).
  - 0.1~4: 모든 프레임을 ts 시각에(시계 = 시작 + 배속 × 경과). 6~32: keyframes 만, 간격 ≥ |배속|/15 초(벽시계 초당 15장 이하). −1~−4: GOP 를 뒤에서부터(REVERSE_GOP_BEGIN/END). −6 이하: I-frame 역순.
  - seek: 요청 시각 이전 가장 가까운 IDR 부터, STREAM_INFO 에 display_from_us. step ±1(일시정지 상태, −1 은 GOP 재전송 + display_from_us). pause 하면 그 위치까지 보냄.
  - GAP{stream_id, from_us, next_us|null}(2초 이상 틈), 카메라 끝이면 GAP(null) + EOS(하위 id), 모두 끝나면 EOS(부모 id). 모든 카메라가 공백이면 시계를 다음 녹화로 옮긴다.
  - 재생 하한(floor_us)보다 이른 프레임은 보내지 않음. 인증 실패 레코드는 건너뛰고 `nvr::log::json` 경고.
  - writable() 이 false 면 보내기 · 시계를 멈췄다가 이어 감(손실 없음).
- [x] `src/playback/routes.*` — `playback::registerRoutes`: timeline(res_ms 병합 · eventMarks · PLAYBACK 없는 카메라 제외 · 전부 없으면 403 · 재생 제한 이전 잘라 냄), calendar(제한 이전 날은 rec=false), events(EVENT 카메라만 · 커서 · 필터), POST events/:id/ack.
- [x] `src/media/media_server.*` — `media::MediaServer`(asio, 자체 스레드, pimpl): HELLO 검증(실패 → ERROR unauthorized 보내고 끊음), OPEN_LIVE(LIVE 검사, auto/sub→1, main→0, STREAM_INFO 뒤 FRAME), OPEN_PLAYBACK(카메라별 PLAYBACK · 재생 제한, 하위 stream_id = sid*1000+i+1), CONTROL(play·pause·seek(제한 재검사)·speed·step), CLOSE, PING 5초마다 · 15초 무수신이면 끊음, 송신 큐 2MB 초과 시 라이브는 Consumer false(→다음 IDR), 재생은 writable false.
- [x] 시험 — 아래 "검증".

### 추가 지시(2026-10-23, main PRD R18 · R19.5 · R19.9 · R20 중 이 카드 범위) — 2턴째
기준 문서: `git show main:docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md` 의 R18 · R19.5 · R19.9 · R20, FRAME 확장 바이트 순서는 `git show main:docs/designs/nvr-architecture.html` 의 "Media FRAME 메시지" 그림.
- [x] 미디어 티켓 `media/ticket.{h,cpp}`: `issueTicket` · `verifyTicket`(kc_hmac_sha256, 상수 시간 비교, 만료) · `ITicketKeys`(1단계 `DbTicketKeys` — nvr.db 노드 로컬 값에 ISecretBox 로 감싼 32B, `StaticTicketKeys`). HELLO 가 `{"ticket":…}` 이면 티켓의 cam · ops · from/to 로 OPEN_LIVE · OPEN_PLAYBACK · seek 를 판정. 토큰 경로는 그대로.
- [x] REST `media/endpoint_routes.{h,cpp}`: `GET /api/v1/cameras/:id/media-endpoint?mode=live|playback&from=&to=` → 자기 주소 하나 + 티켓(LIVE/PLAYBACK 권한, 재생 하한으로 from 을 올림, 구간 전체가 하한 이전이면 403 playback_limit).
- [x] 스트림 사다리 `live/ladder.{h,cpp}`: `ladderOf`(H.264/H.265 프로파일 높이 순, max_sessions 기본 3) · `pickStep`(타일 높이 이상 중 가장 작은 단계, 없으면 가장 큰 것, 한도면 가장 가까운 열린 단계) · 프로파일 ↔ stream 번호(record 0 · live 1 · 그 밖 2+위치) · `DbLadderSource`. OPEN_LIVE `"stream":"auto","tile_px":{…}` → 고른 단계를 구독하고 STREAM_INFO 에 `profile` · width · height.
- [x] 저지연: `LiveHub::subscribeDelivery`(rx_us · catch_up) · `activeStreams`. 라이브 FRAME 은 헤더 flags bit0 + payload 메타 뒤 i64 rx_us · i64 tx_us(tx 는 async_write 직전에 채움), GOP 캐시의 오래된 프레임은 frame_flags bit4(catch_up). 시청자별 라이브 큐가 300 ms 분량(보내지 못한 가장 오래된 라이브 프레임 대기 시간)을 넘으면 다음 IDR 까지 건너뜀. `MediaServer::liveLatency()` 로 p50/p99/max.
- [x] 재생 상한 `PlaybackSession::Options::ceil_us`(티켓 to 를 넘으면 GAP(null)+EOS).
- [x] 시험: 티켓 위조 · 본문 바꿔치기 · 다른 키 · 만료 · 다른 카메라 · ops 없음 · 재생 구간, media-endpoint, tile_px 별 단계 · 세션 한도, catch_up · rx/tx, 서버 내부 지연 p99 기록, 재생 상한, activeStreams.

## 코드 위치(새로 온 사람용)
- `apps/nvr-server/src/live/live_hub.{h,cpp}` · `ladder.{h,cpp}` · `CMakeLists.txt` (DEPS nvrsrv_common nvrsrv_db)
- `apps/nvr-server/src/playback/playback_session.{h,cpp}` · `routes.{h,cpp}` · `CMakeLists.txt` (DEPS nvrsrv_api nvrsrv_auth nvrstore sqlite3)
- `apps/nvr-server/src/media/media_server.{h,cpp}` · `ticket.{h,cpp}` · `endpoint_routes.{h,cpp}` · `CMakeLists.txt` (DEPS nvrsrv_api nvrsrv_auth nvrsrv_live nvrsrv_playback kcrypto asio)
- `apps/nvr-server/tests/live/live_hub_test.cpp` — 늦은 구독자 첫 프레임 key · key 전 구독 · 느린 소비자(1.5초 멈춤 / false) IDR 건너뜀 + 빠른 소비자 무손실 · acquire/release 횟수 · Consumer 안 unsubscribe
- `apps/nvr-server/tests/playback/synth.{h,cpp}` — 정적 대상 `nvr_playback_synth`: 임시 볼륨에 KeyStore/KeyRing 으로 암호화한 .nvb(가짜 H.264 AU, 30fps, IDR 30프레임마다, 세그먼트 4초, 공백 구간 선택)를 쓰고 RecIndex 에 등록. Media 시험도 링크한다.
- `apps/nvr-server/tests/playback/playback_test.cpp` — 1x 페이싱(±20%) · 8x/32x I-frame 전용 · 1초 창 15장 이하 · seek IDR + display_from_us · −1 GOP 역순 + 플래그 · −8 I-frame 내림차순 · GAP next_us · 끝 GAP(null)+EOS(하위→부모) · 공백 안에서 시작 · 재생 하한 · 인증 실패 건너뜀 · step ±1 · 두 카메라 한 시계 · 송신 큐 가득 시 무손실 정지 · 옵션 검증
- `apps/nvr-server/tests/playback/routes_test.cpp` — 지역 상속 · 카메라 deny · 2시간 제한 프로파일로 timeline/calendar/events/ack
- `apps/nvr-server/tests/media/media_server_test.cpp` — asio 소켓 + nvrcore `Decoder` 클라이언트: 잘못된 토큰 · HELLO 전 요청 unauthorized+끊김, LiveHub 합성 프레임 OPEN_LIVE(auto→1, main→0, CLOSE→release, PING/PONG), 프로파일 권한(상속 허용 · deny 우선 · 규칙 없음 forbidden), playback_limit(시작 · seek), forbidden 카메라 섞인 재생, 끝까지 재생 GAP(null)+EOS

## 검증(이 세션에서 돌린 명령과 결과)
- 기준선: 변경 전 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 0, 154 시험 통과.
- 빌드: `cmake --build build/check --config Release --target nvrsrv_live_test nvrsrv_playback_test nvrsrv_media_test` → /W4 경고 · 오류 없음.
- `build/check/bin/Release/nvrsrv_live_test.exe` → 5/5 통과.
- `build/check/bin/Release/nvrsrv_playback_test.exe` → 19/19 통과(3회 반복 모두 통과).
- `build/check/bin/Release/nvrsrv_media_test.exe` → 5/5 통과.
- `ctest --test-dir build/check -C Release -j8 --timeout 300` → 183/183 통과(병렬에서도 시간 시험 통과).
- 최종 `scripts/check.ps1` → 결과는 아래 "최종 검사" 에 적는다.

## 최종 검사
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 183`(기준선 154 + 새 시험 29: live 5 · playback 19 · media 5). 전체 197.96초.

### 2턴째(추가 지시) 검증
- `cmake --build build/check --config Release --target nvrsrv_live_test nvrsrv_playback_test nvrsrv_media_test` → /W4 경고 · 오류 없음.
- `nvrsrv_live_test.exe` 7/7 · `nvrsrv_playback_test.exe` 20/20 · `nvrsrv_media_test.exe` 12/12 통과. 서버 내부 지연(허브 도착 → 소켓 송신, 300 프레임): p50 81 µs · p99 2043 µs · max 3824 µs.
- 최종 `scripts/check.ps1` → 아래 "2턴째 최종 검사".

## 2턴째 최종 검사
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, `100% tests passed, 0 tests failed out of 193`(1턴째 183 + 새 시험 10). 전체 71.61초.

## 남은 일 · 다른 카드에 넘길 것
- c10(src/app): `LiveHub` 를 `CameraSessionManager` 의 sink 로 붙이고(`addSink`), `MediaServer` 를 `MediaDeps{auth, perms, hub, recindex, keyring, &ticket_keys, &ladder}`(`media::DbTicketKeys(db, secrets)` · `live::DbLadderSource(db)`)로 만들어 `media_port` 에서 start, `playback::registerRoutes(api, recindex, perms)` 와 `media::registerEndpointRoutes(api, perms, ticket_keys, {"tcp://<자기 주소>:<media_port>", node_id})` 를 부른다. 종료 순서는 MediaServer.stop → LiveHub 소멸.
- c7(ingest): `acquireLive(camera, stream)` 의 stream 이 2 이상이면 `live::profileForStream(camera, stream)` 의 프로파일 rtsp_uri 로 채널을 열고 `onFrame(camera, stream, …)` 으로 넣는다(DECISIONS 22).
- PRD/nvrcore(다른 카드): FRAME 시각 확장(헤더 flags bit0)과 catch_up(bit4), 티켓 ops · 시각 형식을 R13 · R19.5 에 적으면 `decodeFrameMessage` 를 nvrcore 로 옮길 수 있다(DECISIONS 14 · 19).
- nvrstore(다른 카드): `RecIndex::eventById`/`eventCameras`, `updateFilePath` 가 있으면 routes.cpp 의 직접 SQL 과 시험의 UPDATE 를 지울 수 있다(DECISIONS 8 · 13).
- 계약 변경이 필요하면: MediaDeps 에 AuditLog 를 넣어 재생 감사(R8.5)를 남긴다(DECISIONS 12).
