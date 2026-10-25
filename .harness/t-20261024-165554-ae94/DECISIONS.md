# 결정 기록 — T4(Media TLS · 연결 상한 · HELLO/OPEN 계약)

## 1. TLS 공급자 · HELLO_OK 노드 정보를 어디로 받나
- options: ① `MediaDeps` 에 `tls` · `node_id` · `epoch` · `versions` 필드를 뒤에 더한다 ② 새 `MediaOptions` 구조체 + 생성자 인자 ③ 생성자 오버로드 `MediaServer(MediaDeps, std::shared_ptr<TlsProvider>)`
- chosen: ① — `std::shared_ptr<nvr::tls::TlsProvider> tls`(nullptr = 평문), `std::string node_id`, `std::function<int64_t()> epoch`(없으면 0), `nlohmann::json versions`(기본 빈 객체)
- why: 계약은 "옵션/생성자가 tls 를 받는다" 이고 MediaDeps 가 이미 그 옵션 구실(계약 밖 확장 tickets · ladder 도 여기)을 한다. 필드를 뒤에 더해 server.cpp 의 기존 집합 초기화 `MediaDeps{auth, perms, hub, *index, keyring, &tickets, &ladder}` 가 그대로 컴파일된다(배선 카드 c11 은 `deps.tls = …` 만 더하면 된다).
- effect: 서버 조립(c11)이 `deps.tls` · `deps.node_id` · `deps.epoch`(ClusterService::epoch) · `deps.versions`(H6/c28 이 `{sw, schema, proto}` 를 채움)를 넣어야 한다. 바꾸려면 필드를 별도 구조체로 옮기기만 하면 된다.

## 2. HELLO 에 proto 가 없을 때
- options: ① 1 로 본다 ② `unsupported` 로 거절
- chosen: ① — 있고 1 이 아니면 `unsupported`(fatal, details `{what:"proto"}`)
- why: 지금 클라이언트(apps/nvr-client — 이 작업 범위 밖)와 통합 시험 도우미(server_env.cpp)가 proto 를 싣지 않는다. 거절하면 그 둘이 깨진다.
- effect: 클라이언트가 proto 를 싣게 되면 `media_server.cpp` 의 `hello()` 에서 "없으면 거절" 로 한 줄 바꾸면 된다.

## 3. 티켓으로 붙은 연결의 티켓 없는 OPEN
- options: ① HELLO 티켓으로 판정(지금 동작 유지) ② 거절(티켓 필수) ③ 티켓의 u 로 Principal 을 만들어 실효 권한으로
- chosen: ①
- why: 기존 시험(TicketHelloRejectsForgedExpiredAndOtherCamera · TicketPlaybackRangeIsEnforced · MediaEndpointIssuesTicketReflectingPermissions)이 "HELLO 티켓 하나로 OPEN" 을 쓰고 계속 통과해야 한다. 권한이 티켓의 cam · ops · 구간보다 넓어지지 않는다.
- effect: 3단계 노드에서 OPEN 마다 티켓을 강제하려면 `openTicket()` 의 `!v` 분기를 바꾼다.

## 4. OPEN 의 티켓이 틀렸을 때의 오류
- options: ① 서명 · 형식 · 만료는 `unauthorized`, 다른 사용자 · cam · ops 는 `forbidden` — 둘 다 그 스트림만(fatal:false) ② 표대로 `unauthorized` 면 연결 종료
- chosen: ①
- why: 타일 하나의 티켓이 만료됐다고 같은 연결의 다른 영상까지 끊는 것은 지나치다. 연결 단위 인증(HELLO)의 `unauthorized` 는 그대로 연결 종료다.
- effect: 연결 종료로 바꾸려면 `openTicket()` 의 error 호출에 fatal=true 를 준다.
- PRD 변경 필요: R12.3 `unauthorized` 행 · 처리 "연결 종료" — 이유: OPEN 마다 티켓을 보는(R13.1) 경우 스트림 하나의 티켓 실패가 연결 전체를 끊게 된다 — 제안: "HELLO 면 연결 종료, OPEN 티켓이면 스트림 오류" 로 나눈다.

## 5. 인증 뒤 프레이밍 오류(magic 틀림)도 payload_too_large 로 알리나
- options: ① Decoder 실패는 모두 `payload_too_large{limit}` 뒤 종료 ② 헤더를 따로 읽어 구분
- chosen: ①
- why: nvrcore Decoder 는 실패 까닭을 내지 않는다(이 카드 밖 파일). 어느 쪽이든 연결을 닫는 것은 같다.
- effect: 구분이 필요하면 Decoder 에 실패 까닭을 더하는 카드가 고친다.

## 6. 치명 ERROR 뒤 닫는 방식
- options: ① ERROR 를 보낸 뒤 바로 close ② 송신 쪽만 닫고(shutdown_send) 남은 수신을 버리다 상대가 닫거나 1초 뒤 close
- chosen: ②
- why: 상대가 계속 보내는 중(예: rate_limited)에 읽지 않은 수신을 둔 채 닫으면 Windows TCP 가 RST 를 보내 상대가 ERROR 를 읽기 전에 버렸다(시험에서 재현). 1초 상한으로 자원은 묶인다.
- effect: `finish()` 의 1초를 바꾸거나 ①로 되돌릴 수 있다.

## 7. 통합 시험 도우미 MediaClient 가 PONG 을 하지 않는다(소유 밖)
- 이 카드로 서버는 2초 PING · 6초 무수신 끊김(이전 5초 · 15초)이 됐다. `apps/nvr-server/tests/integration/server_env.cpp` 의 MediaClient 는 PING 에 답하지 않으므로, 6초 넘게 아무것도 보내지 않는 통합 시험은 끊길 수 있다(지금 시험들은 그 안에 끝나 통과 — check.ps1 결과 참조).
- 바꿀 곳: server_env.cpp 를 가진 카드가 MediaClient 의 읽기 루프에서 PING 을 받으면 PONG 을 보내게 한다(tests/media/media_env.h 의 Client 가 그렇게 한다).
