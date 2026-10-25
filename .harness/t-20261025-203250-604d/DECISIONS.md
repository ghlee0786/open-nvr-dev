# 결정 기록 — E2 SSE 이벤트 스트림(c3)

## 1. 잠긴 세션의 SSE 연결을 어떻게 받을까(ApiServer::route 의 세션 가드는 잠긴 세션의 GET 을 423 으로 막는다)
- options: (a) api_server.cpp 의 허용 목록에 /events/stream 추가 (b) publicRoute 로 등록하고 sse.cpp 에서 직접 validate
- chosen: (b)
- why: api_server.cpp 는 이 카드의 소유 경로 밖이고, (b) 는 한 파일 안에서 끝난다. 화면 잠금 세션도 알람 요약 · 잠금 해제 알림을 받아야 한다(R8.6). pattern: reuse · follow-recommended
- effect: 401 · 403(password_change_required) 판정을 sse.cpp 가 따로 한다. 403/423 감사(access.denied)는 남기지 않는다(거부할 일이 401 · 429 뿐). 나중에 ApiServer 가 "잠금 허용 GET" 옵션을 가지면 route 로 옮기면 된다.

## 2. 사용자당 4 연결을 넘을 때의 응답
- options: (a) 429 rate_limited{retry_after_s} (b) 409 conflict (c) 연결을 받고 가장 오래된 것을 닫기
- chosen: (a) 429 `rate_limited{retry_after_s: 2}` + `Retry-After: 2`
- why: PRD R23 표(“SSE | 사용자당 동시 4 | 429 rate_limited”)와 오류 코드 표(rate_limited → retry_after_s)에 이미 있다. 2초는 끊긴 연결이 다음 keepalive 쓰기에서 빠지는 시간. pattern: follow-recommended
- effect: PRD R12.4 에 적었다. 값은 sse.cpp 의 `retry` 상수.

## 3. 화면 잠금 세션에 보내는 "미처리 알람 수 · 최고 심각도" 의 형태와 출처
- options: (a) 새 type `alarm_summary{count, max_severity}` 를 허브가 연결마다 만들어 보냄 — 잠긴 뒤 들어온 권한 있는 event · alarm 을 셈 (b) events.db 의 미확인(acked=false) 이벤트를 질의해 셈 (c) event 의 data 를 줄여 보냄
- chosen: (a). 세션 단위로 세고(같은 세션의 연결 여럿이 한 이벤트를 두 번 세지 않게 id 로 막음), 잠길 때 · 잠긴 채 연결할 때 · 값이 바뀔 때 보낸다. 풀리면 `session{unlocked}` 뒤 `reset`.
- why: 알람(R15)은 2단계라 1단계에는 알람 표가 없고, events.db 미확인 수를 세려면 페이지를 다 돌아야 하며 SseHub 가 EventIndex 를 따로 받아야 한다. (a) 는 허브 안에서 끝나고 시험 가능하며, 형태는 PRD 에 적어 나중에 출처만 바꿀 수 있다. (c) 는 같은 type 의 data 모양이 연결마다 달라져 클라이언트가 헷갈린다. pattern: follow-recommended · reuse
- effect: PRD R12.4 표에 `alarm_summary` 행과 잠금 규칙을 더했다. 알람 엔진이 생기면 LockInfo 의 셈을 "미처리 알람 수" 질의로 바꾸면 된다(sse_hub.cpp `summary`).

## 4. session 종료 사유(revoked · expired · replaced)를 어떻게 알아낼까
- options: (a) AuthService::subscribeSessionState 가 사유를 넘기게 바꿈 (b) 허브가 연 때 읽어 둔 세션 정보(kind · created_us · absolute_until_us)와 지금 상태로 가림 (c) 늘 revoked
- chosen: (b) — 절대 시간이 지났거나 잠긴 관리 세션이 끝나면 expired, 같은 사용자의 새 세션이 5초 안에(그리고 이 세션보다 뒤에) 생겼으면 replaced, 아니면 revoked.
- why: auth/** 와 그 계약은 c2(M5) 몫이고 auth_service.cpp 는 공용 허브 파일이다(계약 3 은 기존 구독 그대로 쓰라고 했다). pattern: autonomy · follow-recommended
- effect: 다른 사용자의 force 로그인(관리 프로파일 1인 제한)으로 끊긴 세션은 revoked 로 나간다. **바꿔야 할 곳(다음 카드)**: `auth/auth_service.h` 의 `subscribeSessionState` 콜백에 사유(endSession 의 reason · timeout 의 absolute/idle · login force 의 replaced)를 넘기면 `SseHub::endReason` 을 지우고 그 값을 쓰면 된다.

## 5. recording_state · camera_state 를 무엇으로 낼까(CameraSessionManager 에는 상태 콜백이 없다)
- options: (a) 이미 있는 IFrameSink(`sessions.addSink`)로 녹화 채널(stream 0)의 onStreamInfo · onChannelDown 을 받아 냄 (b) ingest 에 상태 콜백을 더함 (c) 내지 않음
- chosen: (a) — 올라오면 `camera_state{online}` + `recording_state{recording, since_us}`, 내려가면 `camera_state{offline}` + `recording_state{gap, reason:"camera", since_us}`. 같은 상태의 재통지는 한 번만.
- why: 목표가 "이미 있는 콜백으로 이을 수 있는 것만, server.cpp 는 등록 한 줄" 이고 ingest/** 는 소유 밖이다. pattern: reuse
- effect: sink 에는 끊긴 이유가 오지 않아 다음은 아직 못 낸다 — `camera_state` 의 `failure_class` · `auth_failed` · `unsupported`, 일부러 닫은 채널(카메라 끄기 · Standby)의 `not_recording`(지금은 gap/camera 로 나간다), R15 판정(durable_us > 10초 · disk · crypto · key · clock 사유). 아래 11번 목록의 녹화기 · 수집 발행 지점이 그 자리다.

## 6. Last-Event-ID "링 안" 의 판정
- options: (a) 그 id 의 항목이 링(60초 · 1,000건, 지금 시각으로 다듬은 뒤)에 있을 때만 이어 줌 (b) 그 id 뒤의 항목이 모두 링에 있으면 이어 줌(조용했던 61초 뒤에도)
- chosen: (a)
- why: 카드 문구("61초 지남 · 1,000건 넘음 → reset")와 시험 기준(가짜 시계 61초 뒤 reset)에 그대로 맞는다. pattern: follow-recommended
- effect: 61초 동안 이벤트가 없었어도 다시 붙으면 reset 이다(클라이언트가 상태를 한 번 더 읽을 뿐). `SseHub::open` 의 lower_bound 판정을 바꾸면 (b) 가 된다.

## 7. id 시작값
- options: (a) 1 부터 (b) 기동 시각(us)부터
- chosen: (b)
- why: 서버를 다시 띄운 뒤 클라이언트가 옛 Last-Event-ID 를 보내면 (a) 는 새 링의 다른 이벤트와 번호가 겹쳐 잘못 이어 줄 수 있다. (b) 는 새 번호가 늘 더 커서 reset 으로 간다. pattern: follow-recommended
- effect: PRD R12.4 에 적었다. JSON 이 아닌 `id:` 줄이라 53bit 문제는 없다.

## 8. 권한 판정 기준 · 캐시
- options: (a) cameraPerms ≠ 0(GET /cameras 와 같음) (b) LIVE 또는 EVENT 비트
- chosen: (a). 연결마다 카메라별 결과를 캐시하고, perm_changed 때 Principal(프로파일)을 다시 읽고 캐시를 비운다.
- why: 카메라 목록에 보이는 카메라의 상태는 받아야 한다(목록과 같은 기준). 판정은 그 연결의 스레드에서 해 publish 는 DB 를 기다리지 않는다(계약 3 “막지 않는다”). pattern: reuse
- effect: PRD R12.4 에 적었다. 기준을 바꾸려면 `SseHub::cameraAllowed` 한 곳.

## 9. 화면 잠금 세션에 perm_changed · config_changed 등 카메라 정보가 없는 type 도 막을까
- options: (a) session · alarm_summary 만 (b) 카메라 정보가 없는 type 은 통과
- chosen: (a)
- why: PRD "미처리 알람 수 · 최고 심각도만" 을 글자 그대로 따르고, 풀릴 때 reset 으로 다시 읽게 하므로 잃는 것이 없다. pattern: follow-recommended
- effect: sse_hub.cpp `pump` 의 `if (screen)` 분기.

## 10. config_changed 를 db->subscribe 로 바로 낼까
- options: (a) 이번에 낸다 (b) 남긴다
- chosen: (b)
- why: 목표의 최소는 camera_state · recording_state 이고, 복제 테이블(sessions · users …) 변경을 그대로 내면 범위 · 권한 규칙을 따로 정해야 한다(새 결정이 커진다). pattern: follow-recommended
- effect: 아래 목록에 남겼다.

## 11. 남은 발행 지점(각 영역이 `ctx.sse->publish(type, data, scope)` 한 줄을 더하면 된다)
| type | 발행할 곳 | 메모 |
|---|---|---|
| `event` | `ingest/camera_session_manager.cpp` `event()` · 이벤트 엔진(onvif 이벤트 · 규칙) | scope.camera_id 필수. data 는 이벤트 행 |
| `camera_state` 의 `failure_class` · `auth_failed` · `unsupported` | `ingest/camera_session_manager.cpp` `onClosed` · `onvif/` 조사 결과 | 지금은 sink 로 online/offline 만 |
| `recording_state` (R15 판정 · 사유 disk · crypto · key · clock · not_recording) | `record/recorder.cpp`(durable_us 감시 · fail) · `server.cpp` setRecordingAllowed | 지금은 sink 로 recording/gap(camera)만 |
| `config_changed` | `db->subscribe`(설정 테이블) 또는 각 쓰기 라우트 | 범위 규칙을 정해야 함(카메라 행은 camera_id 범위) |
| `cluster` | `cluster/cluster_service.cpp` on_role_change · 하트비트 | |
| `crypto` | 암호 모듈 상태(selftest · reinit 라우트) | |
| `storage` | `record/storage_manager.cpp` · drain/undrain 라우트 | |
| `tls` | `nvrtls` 만료 감시 · activate 라우트 | |
| `export` | `exports/` ExportRunner 진행 | scope.user_id(요청자) |
| `audit_capacity` | `auth/audit_log.cpp` 용량 판정 | |
