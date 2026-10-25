# 결정 기록 — N4 PullPoint 이벤트 구독

## 1. 받은 알림을 어디로 넘기나(OnvifManager 에는 EventIndex 가 없고 server.cpp 는 고치지 않는다)
- options: ① OnvifManager 생성자에 EventIndex* 를 더한다(server.cpp 수정 필요) ② `setEventSink(std::function<void(const dto::Event&)>)` 를 두고 기본은 로그만 ③ onvif 안에서 events.db 를 따로 연다
- chosen: ② — 기존 이벤트 경로와 같은 `dto::Event` 모양으로 만들어 넘기고, 싱크가 없으면 `nvr::log::json` 으로만 남긴다
- why: 목표가 "기존 이벤트 경로(없으면 로그 + 콜백 std::function)" 이고 server.cpp 를 고치지 말라고 했다. dto::Event 모양이면 나중에 `[&](auto& e){ index->events().insert(e); }` 한 줄로 잇는다 (pattern: follow-recommended · reuse)
- effect: 지금은 알림 · camera.event_unavailable 이 로그에만 남는다. 서버 조립(H1 또는 후속 카드)이 `onvif.setEventSink(...)` 한 줄을 더하면 events.db 에 들어간다

## 2. 알림 이벤트의 type 이름
- options: ① 고정 `onvif.notification` + data.topic ② `onvif.<topic>` ③ motion · tamper 등으로 바로 사상
- chosen: ① — `type="onvif.notification"`, `source="onvif"`, `data={topic, property_operation, source, data}`, `start_us = UtcTime − time_offset_ms`
- why: 규칙 평가(EventEngine)는 이 카드 밖이다. 토픽 사상을 지어내지 않고 원래 정보를 그대로 둔다 (pattern: follow-recommended)
- effect: 규칙 엔진이 data.topic 으로 사상한다. 이름을 바꾸려면 `pullpoint.cpp` 의 `ev.type` 한 곳

## 3. camera.event_unavailable 을 얼마나 자주 내나
- options: ① 실패할 때마다(30초마다) ② 사용 가능 → 불가로 바뀔 때 한 번(로그는 매번)
- chosen: ②
- why: 계속 실패하는 카메라가 하루 2,880건씩 이벤트를 쌓지 않게. 상태는 `eventStatus()` 로 늘 보인다
- effect: 구독이 한 번 성공한 뒤 다시 실패하면 또 낸다. 매번 내려면 `PullPointSubscriber::unavailable` 의 `first` 검사를 뺀다

## 4. 진단 화면 표시 — ingest/routes.cpp 는 이 작업이 고칠 수 있는 경로 밖이다
- options: ① 새 REST 라우트를 onvif 에 만든다 ② `OnvifManager::eventStatus(id)` 만 두고 진단 라우트 연결은 기록으로 넘긴다 ③ 상태를 DB capabilities 에 쓴다
- chosen: ② — `eventStatus(id)` = `{"state":"idle|starting|subscribed|unavailable|stopped","reason"?,"detail"?,"since_us","retry_at_us"?,"address"?,"notifications","renewals"}`
- why: 계약에 없는 API 를 지어내지 않고, 런타임 상태를 영구 저장소에 섞지 않는다 (pattern: follow-recommended)
- effect: **바깥에서 고칠 것** — `apps/nvr-server/src/ingest/routes.cpp` 의 `GET /api/v1/cameras/:id/diagnostics` 가 `d["events"] = onvif.eventStatus(id)` 를 붙여야 화면에 보인다(라우트가 OnvifManager 를 받도록 registerRoutes 인자 하나 · server.cpp 등록 한 줄). 그 전까지는 로그 `camera.event_unavailable` 로 확인한다

## 5. 남은 구독 주소를 언제 해제하나
- options: ① 시작 때 남은 주소가 있는 모든 카메라에 Unsubscribe ② 그 카메라를 구독할 때(lease 를 가진 노드에서) Create 전에 Unsubscribe
- chosen: ② — 구독기가 Create 전에 한 번 시도하고, 결과와 무관하게 주소를 지운다
- why: Standby 노드가 Active 의 살아 있는 구독을 끊을 위험을 없앤다. 해제하지 못한 구독도 카메라 쪽에서 60초 뒤 끝난다
- effect: lease 가 없는 노드에 남은 주소는 다음에 그 노드가 담당이 될 때 해제를 시도한다

## 6. 구독 주소(SubscriptionReference/Address)의 host 가 카메라 쪽 IP 일 때
- options: ① 그대로 보낸다 ② host 가 events 주소와 다르면 events 주소의 host:port 로 바꿔 보낸다(wsa:To 는 원래 주소)
- chosen: ②
- why: probe 가 services 주소를 "실제로 닿은 host" 로 바꾸는 것(onDevice)과 같은 이유 — NAT · 다른 망 주소. 구독 관리자는 events 서비스와 같은 HTTP 서버에 있다
- effect: 다른 포트의 구독 관리자를 쓰는 카메라라면 `pullpoint.cpp` 의 `reachable()` 을 고친다

## 7. 정상 종료 · 실패 때 Unsubscribe 가 실패하면 저장한 주소를 어떻게 하나
- options: ① 늘 지운다 ② Unsubscribe 가 성공할 때만 지운다
- chosen: ② — 못 지운 주소는 다음 시작 때 다시 해제를 시도한다(시작 때 남은 주소 해제는 결과와 무관하게 지운다 — 한 번만 시도)
- why: 카메라가 잠깐 끊긴 사이 종료해도 다음 시작에서 슬롯을 비울 기회를 남긴다
- effect: `pullpoint.cpp` 의 `if (u.ok && persist_)`

## 8. GetServiceCapabilities 가 실패한 카메라
- options: ① ws_pullpoint=false 로 저장 ② 키를 두지 않는다 ③ GetServices 의 Capabilities 속성으로 대신 채운다
- chosen: ② — 키가 없으면 구독하지 않는다
- why: 목표가 "Events GetServiceCapabilities 를 불러" 저장하라고 한다. 모르는 값을 false 로 단정하지 않는다
- effect: 재조사하면 다시 시도한다. ③ 으로 넓히려면 `probe.cpp stepServices` 에서 `info->capabilities["events"]` 를 읽는다

## 10. 시험 exe 직접 실행 금지 지시를 어떻게 반영하나
- options: ① 앞서 직접 돌린 결과를 그대로 둔다 ② ctest 로 다시 돌려 확인하고, 이후 모든 시험은 ctest 로만 돌린다
- chosen: ② — 남은 프로세스가 없는지 먼저 확인했고, `ctest -R "Onvif|PullPoint"` 로 43/43 통과를 다시 확인했다
- why: 지시가 앞선 방식보다 앞선다. 다시 돌리는 비용이 작다 (pattern: verify)
- effect: 앞의 부하 시험(실행 파일 6개 동시 · 직접 실행) 결과는 기록으로만 남긴다. 다시 재려면 `ctest -R "Onvif|PullPoint" --repeat until-fail:N` 을 쓴다

## 9. PRD 반영
- options: ① PRD 를 고친다 ② 고치지 않는다
- chosen: ② — 이 작업은 `docs/` 를 고칠 수 없다(경로 제한). 계약 자체는 바꾸지 않았다(capabilities.events = {ws_pullpoint, max_pullpoints} 는 계약 그대로)
- effect: **바깥에서 고칠 것** — PRD R5.3 `capabilities` 주석(“events(topics · pullpoint)”)에 `last_subscription`(노드가 남긴 구독 주소 {address, reference_parameters}) 키를 적어 두면 좋다
