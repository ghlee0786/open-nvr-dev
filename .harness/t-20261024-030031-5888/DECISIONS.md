# DECISIONS — c4 서버 연결(계약 7)

1–9 는 앞선 시도(t-20261024-014917-ca42, 커밋 848f775)의 결정을 그대로 이어받았다. 10 은 이번 작업에서 새로 정했다.

## 10. 되돌려진 앞선 시도를 다시 쓰나, 새로 만드나
- options: (a) 848f775 의 net 코드 · 시험 · FakeHttpServer 를 그대로 되살린다 · (b) 처음부터 다시 쓴다 · (c) 되살리고 서버 시험 실패를 피하도록 고친다
- chosen: (a)
- why: 통합 브랜치 검사 로그(`.harness-worktrees/f-20261024-002920-8040-int/build/check/Testing/Temporary/LastTest.log`, 02:49–03:00)에서 실패 3건은 `ClusterTest.PromotesWhenActiveStopsAndWitnessVisible`(승격 시간 195ms < 700ms) · `ClusterTest.OldActiveStepsDownOnHigherEpoch` · `Ingest.ReconnectsAfterPublisherRestartWithCachedSessionAndKeepsRecording` — 모두 서버 시험이고 시간에 민감하다. 이 카드의 시험 19개는 같은 실행에서 모두 OK 였다. ctest 는 직렬로 돌고 net 시험은 프로세스를 띄우지 않으므로 서버 시험에 영향을 줄 길이 없다. 서버 시험 · 코드는 이 카드가 고칠 수 없는 경로다(기준 실패 정리는 t-20261024-025814-7803 몫).
- effect: 코드는 848f775 와 같다. 서버 시험이 다시 흔들리면 이 카드 탓이 아니므로 그 시험 쪽을 고쳐야 한다.

## 1. 계약 7 의 타입을 어느 헤더에 두나
- options: (a) net/types.h 하나에 모두 · (b) 쓰는 클래스 옆에 나눠 둠
- chosen: (b) — `net/rest_client.h`(ApiError · ApiResult · RestClient · normalizedBaseUrl) · `net/sse_client.h`(SseEvent · SseClient) · `net/session_manager.h`(MediaEndpoint · SessionManager) · `net/rest_layout_remote.h`
- why: 계약은 헤더 이름을 정하지 않았고, 계약 1 의 예시가 `#include "net/rest_client.h"` 다. session_manager.h 하나만 포함하면 모든 타입이 따라온다.
- effect: c11 은 `net/session_manager.h` · `net/rest_layout_remote.h` 만 포함하면 된다. 옮기려면 헤더만 나누면 된다.

## 2. 진행 중이던 요청을 장애 조치 때 어떻게 끝내나("재시도하거나 Offline 오류로 끝낸다(문서화)")
- options: (a) 모두 재접속까지 붙잡아 두었다 한 번 재시도 · (b) 연결 실패 · 503 은 그 오류로 바로 끝내고, 401 만 재로그인 뒤 한 번 재시도
- chosen: (b). 401 로 붙잡힌 요청은 그사이 Reconnecting · LoggedOut 이 되면 `ApiError{0, "offline", …}` 로 끝난다.
- why: 장애 조치는 노드가 모두 죽으면 끝없이 돌므로 붙잡아 두면 호출자(명령 팔레트 · 레이아웃 저장)가 무기한 기다린다. POST 처럼 멱등이 아닌 요청을 연결이 끊긴 뒤 다시 보내면 두 번 적용될 수 있다. RestLayoutRemote 는 계약상 연결 실패를 Offline 으로 돌려주고 LayoutSync 가 재접속(onlineChanged) 뒤 다시 올린다. 401 재시도는 카드가 명시했다.
- effect: 문서는 `net/session_manager.h` 머리 주석. 바꾸려면 RestClient 의 AuthRecovery 같은 훅을 연결 실패에도 걸면 된다.

## 3. 장애 조치 · 조용한 재로그인 중 서버가 자격 증명을 거절하면
- options: (a) 계속 Reconnecting 으로 돈다 · (b) LoggedOut + loginFailed
- chosen: 401(비밀번호가 바뀜 등)이면 (b). 403(session_limit · ip_not_allowed 등)은 다음 노드 · 백오프로 계속 돈다. 처음 login() 은 401 · 403 모두 바로 loginFailed(다른 노드에 묻지 않음 — 같은 사용자 DB 를 복제하므로 같은 답).
- why: "로그인 화면으로 떨어지지 않는다" 는 노드 장애 때의 요구다. 자격 증명이 더는 맞지 않으면 다시 돌아도 영원히 실패하므로 사용자에게 알리는 편이 낫다. 403 은 이전 노드의 세션이 아직 남아 동시 로그인 수에 걸리는 경우처럼 일시적일 수 있다.
- effect: `SessionManager::attempt` 의 조건 한 줄로 바꿀 수 있다.

## 4. SSE 가 없는 서버(지금의 nvr-server)와 HTTP 오류 응답
- options: (a) 모든 끊김 · 오류를 장애 조치로 · (b) 열려 있던 스트림이 끊기거나 연결 자체가 안 될 때만 장애 조치, HTTP 오류는 조용히 재시도, 404 는 멈춤
- chosen: (b)
- why: 서버에 `/api/v1/events/stream` 이 아직 없어 404 가 온다. 이를 끊김으로 보면 로그인할 때마다 재로그인 고리에 빠진다.
- effect: 서버가 SSE 를 넣으면 그대로 동작한다. 404 도 재시도하게 하려면 `SseClient::onFinished` 의 분기 하나를 지우면 된다.

## 5. failedOver 를 언제 내나
- options: (a) 재로그인마다 · (b) 붙은 노드 주소가 바뀌었을 때만
- chosen: (b). sessionRestored 는 장애 조치 재로그인이 성공하면 늘 낸다(같은 노드로 돌아와도 — Media 를 다시 열어야 하므로).
- why: 같은 노드로 다시 붙었는데 "노드 A(Active) 로 전환됨" 을 띄우면 사용자가 오해한다.
- effect: 알림 문구는 `노드 <id>(<Role>) 로 전환됨` — id 가 비면 host:port, role 은 첫 글자를 대문자로(active → Active), 비면 Active.

## 6. 계약 밖으로 더한 RestClient API
- options: (a) SessionManager 가 요청마다 감싼다 · (b) RestClient 에 작은 훅을 더한다
- chosen: (b) `setAuthRecovery(AuthRecovery)`(401 을 받은 요청을 붙잡았다 resume 으로 재시도/종료) · signal `notActive(ApiError)`(503 not_active) · 자유 함수 `normalizedBaseUrl`.
- why: "401 뒤 원래 요청을 한 번 재시도" 는 RestClient 안에서만 원래 요청을 다시 만들 수 있다. 계약의 시그니처는 그대로 두고 더하기만 했다.
- effect: 다른 카드가 쓰지 않아도 된다.

## 7. 시간 제한의 뜻과 시간 초과를 장애 조치로 보나
- options: 시간 제한 = (a) QNetworkRequest::setTransferTimeout(데이터가 오가지 않은 시간) · (b) 요청 전체 시간 / 시간 초과 = 장애 조치 여부
- chosen: (b) 요청 전체 시간(기본 10초, 응답 본문까지). 시간 초과도 http_status 0 이므로 connectionLost 를 내고 장애 조치한다. 단 요청을 보낸 뒤 baseUrl 이 바뀌었으면(이미 다른 노드로 옮김) connectionLost 를 내지 않는다.
- why: 응답하지 않는 노드는 죽은 노드와 같다. 옮긴 뒤 늦게 끝난 옛 요청이 두 번째 장애 조치를 일으키지 않게 한다.
- effect: `RestClient::send` 의 조건으로 바꿀 수 있다.

## 8. media-endpoint 대체 조건과 주소 해석
- options: 대체할 상태 = 404 만 · 404/405/501
- chosen: 404 · 405 · 501 이면 로그인 노드의 `ClusterNode.media`(tcp://host:port 또는 host:port), 없으면 REST 호스트:7081 + token. 그 밖 오류(403 등)는 nullopt + 오류. from · to 는 mode=playback 일 때만 싣는다(서버가 live 에서는 읽지 않음). 주소의 host 가 0.0.0.0 · :: 이면 REST 호스트로 바꾼다. MediaEndpoint.token 은 티켓이 있어도 채운다(티켓이 비면 token HELLO).
- why: 서버 404 는 '카메라 없음' 일 수도 있지만 경로가 없는 옛 서버와 구별할 수 없다 — 그 경우 Media 서버가 OPEN_LIVE 에서 오류를 준다.
- effect: `SessionManager::fetchMediaEndpoint` 한 곳.

## 9. nodes.json 형식과 로그인 후보 순서
- chosen: `{"nodes":[{"id","url","media","role"}]}`(nvrcore dto 의 ClusterNode 그대로). 로그인 후보 = 사용자가 준 주소(순서대로) + 기억한 노드(중복 제거). 장애 조치 후보 = 마지막 로그인 응답의 노드 중 role active → 나머지 목록 순 → 처음 사용자가 준 주소. 주소는 끝 '/' 를 떼고(scheme 없으면 http) 비교한다.
- why: 카드 문구 그대로. 사용자가 준 주소를 뒤에 붙이는 것은 노드가 알린 url(self_url)이 클라이언트에서 닿지 않는 경우를 위해서다.
- effect: 토큰 · 비밀번호 · 사용자 이름은 쓰지 않는다(시험이 확인).
