# PLAN — c4 서버 연결: REST · 로그인 · SSE · 이중화 장애 조치 · media-endpoint (factory f-20261024-002920-8040)

## 목표
apps/nvr-client/src/net/ 에 계약 7(`nvr::client::net`)을 구현하고, tests/support/fake_http_server.h/.cpp 와 tests/net/ 시험을 만든다.
- 계약 원문: 계획 세션 기록 `C:\Users\lsiri\.claude\projects\D--workspace-cpp-nvr--harness-worktrees-f-20261024-002920-8040-plan\*.jsonl` 의 237번째 줄 "contracts"(## 7. 서버 연결(c4)). 이 작업 프롬프트의 카드 목표가 세부 동작을 정한다.
- 서버 쪽 근거(읽기만): apps/nvr-server/src/api/core_routes.cpp(로그인 응답 · 401/403 · me/layout 409), api_server.cpp(503 not_active), media/endpoint_routes.cpp(media-endpoint 형식 · from/to 는 playback 만), app/server.cpp(ClusterNode.media = "tcp://host:port").

## 진행
- [x] `src/net/rest_client.h/.cpp` — ApiError · ApiResult · RestClient(setBaseUrl/token/timeoutMs(기본 10000)/request/get/post/put/del) · signals unauthorized · connectionLost · notActive(더함) · setAuthRecovery 훅(더함) · normalizedBaseUrl
- [x] `src/net/sse_client.h/.cpp` — SseEvent(Q_DECLARE_METATYPE) · SseClient(Accept text/event-stream · Bearer · Last-Event-ID · event/data 여러 줄/id/주석 · 1→2→5초 재접속 · 404 면 멈춤)
- [x] `src/net/session_manager.h/.cpp` — MediaEndpoint · SessionManager(login 후보 순회 · nodes.json · SSE · 장애 조치 · 401 조용한 재로그인 · fetchMediaEndpoint · reportConnectionLost). 진행 중 요청 정책은 헤더 머리 주석에 문서화.
- [x] `src/net/rest_layout_remote.h/.cpp` — RestLayoutRemote(ILayoutRemote): GET/PUT /api/v1/me/layout + If-Match, Ok/Conflict/Offline/Error, online()=Online, onlineChanged
- [x] `tests/support/fake_http_server.h/.cpp` — `nvr::client::test::FakeHttpServer`(아래 사용법)
- [x] `tests/net/net_test.cpp` — 19개 시험(아래)
- [x] 전체 scripts/check.ps1 — 결과는 "검증"

## 동작 요약(새로 오는 사람용)
- 장애 조치 계기: rest_ 의 connectionLost(http_status 0 — 연결 실패 · 시간 초과) · notActive(503 not_active) · SSE disconnected(열린 스트림 끊김 또는 네트워크 연결 실패) · reportConnectionLost. Online 일 때만 시작 → Reconnecting → 후보(role active → 목록 순 → 처음 준 주소)를 auth_(로그인 전용 RestClient)로 차례로 로그인 → 성공하면 토큰 · 노드 갱신, SSE 재시작, Online, (주소가 바뀌었으면) failedOver, sessionRestored. 한 바퀴 실패 → 1→2→5초 백오프 반복. LoggedOut 으로는 logout() 과 401 거절 때만 간다(DECISIONS 3).
- 401: RestClient 가 AuthRecovery 훅으로 요청을 SessionManager 에 맡김 → 같은 자격 증명으로 url_ 에 로그인(Refresh, 상태 그대로 Online) → 붙잡아 둔 요청을 새 토큰으로 한 번 다시 보냄. 재로그인이 연결 실패면 장애 조치로 넘어가고 붙잡힌 요청은 "offline" 오류.
- gen_ 은 login · logout · 장애 조치 시작마다 올려 늦게 온 로그인 응답을 버린다.
- Windows 에서 닫힌 localhost 포트로의 연결은 거절까지 2~4초 걸린다 → 죽은 노드를 먼저 시도하는 시험은 waitFor 를 15~30초로 둔다.

## FakeHttpServer 사용법(c11 도 씀)
`FakeHttpServer s; s.listen(); s.url()` · `s.route("POST", "/api/v1/auth/login", [](const FakeHttpServer::Request& r) { return FakeHttpServer::Response::json(200, {...}); })` (prefix=true 면 접두 일치, 나중에 더한 라우트가 먼저) · `Response::error(status, code, message)` · `Response::sseStream()` 후 `pushSse(event, json, id)`/`pushSseRaw(bytes)`/`sseClientCount()`/`dropSseClients()` · `Response.delay_ms` 로 늦은 응답 · `requests()` / `requests(method, path)` / `clearRequests()` · `close()`(듣기 멈춤 + 모든 연결 끊음) / `restart()`(같은 포트). Request: method · path(쿼리 제외) · query(QUrlQuery) · headers(소문자 키) · body · header(name) · json().

## 시험(tests/net/net_test.cpp, 대상 nvr_client_net_test)
RestClient.BearerJsonBodyAndHeaders · ErrorFormatAndBadJson · TimeoutAndConnectionLost · UnauthorizedSignal /
Session.LoginSkipsDeadServerAndRemembersNodes(죽은 주소 건너뜀 · Bearer · nodes.json 에 비밀번호 · 토큰 없음 · logout 요청 · 다음 실행에 기억한 노드로 로그인) · LoginFailureKeepsServerMessage(401 · 한국어 메시지 그대로 · 다른 노드에 안 물음) · LoginAllDeadFailsWithNetwork · FailoverToNodeBWithoutLoggingOut(A 닫음 → Reconnecting→Online · failedOver("B", url, "노드 B(Active) 로 전환됨") · SSE 도 B) · FailoverRetriesWithBackoffUntilANodeReturns(둘 다 죽음 → 백오프 중 Reconnecting 유지 → B 재시작 뒤 복구, LoggedOut 없음) · NotActive503StartsFailover · ReportConnectionLostOnSameNodeRestoresWithoutNotice · SilentReloginOn401AndRetryOnce · ForwardsSseEvents /
Sse.MultiLineDataCommentsAndIds · ReconnectsWithLastEventId(1초 뒤 Last-Event-ID: 42) · MissingEndpointStopsQuietly /
MediaEndpointTest.TicketFromServer · FallbackWhenServerLacksEndpoint(404 → 노드 media / 없으면 REST 호스트:7081, 403 은 오류) /
RestLayoutRemoteTest.OkConflictOfflineAndIfMatch

## 검증(이 세션에서 돌린 것)
- 빌드: `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:/workspace_cpp/nvr-deps` 뒤 `cmake --build build/check --config Release --target nvr_client_net_test` → warning · error 줄 없음.
  (cmake 는 VS 내장 `C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`. 새 tests/net 폴더는 다시 구성해야 대상이 생긴다.)
- 실행: PATH 에 `nvr-deps\ffmpeg\bin` · `nvr-deps\Qt\6.*\msvc2022_64\bin`, QT_QPA_PLATFORM=offscreen 으로 `build/check/bin/Release/nvr_client_net_test.exe --gtest_repeat=8` → 8회 모두 "[  PASSED  ] 19 tests."(한 회 약 50초).
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, 로그에 warning 0건, "100% tests passed, 0 tests failed out of 336"(c3 때 317 + 이 카드 19개, 비활성 2개는 원래 Disabled).

## 남은 일
- 이 카드 범위 안에서는 없음. 서버의 `GET /api/v1/events/stream` 은 아직 없다(서버 카드 몫) — 지금은 404 를 받고 SSE 를 멈춘다(DECISIONS 4).
- c11: SessionManager · RestLayoutRemote 를 만들고 failedOver/sessionRestored 를 상태 표시줄 · 라이브 재개에 잇는다. Media 끊김은 reportConnectionLost.
