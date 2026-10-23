# PLAN — c4 서버 연결: REST · 로그인 · SSE · 이중화 장애 조치 · media-endpoint (factory f-20261024-002920-8040, 재시도)

## 목표
apps/nvr-client/src/net/ 에 계약 7(`nvr::client::net`)을 구현하고, tests/support/fake_http_server.h/.cpp 와 tests/net/ 시험을 만든다.
- 세부 동작은 이 작업 프롬프트의 카드 목표가 정한다. 서버 쪽 근거(읽기만): apps/nvr-server/src/api/core_routes.cpp(로그인 응답 · 401/403 · me/layout 409), api_server.cpp(503 not_active), media/endpoint_routes.cpp(media-endpoint 형식), app/server.cpp(ClusterNode.media = "tcp://host:port").

## 이번 작업의 경위
- 앞선 시도 t-20261024-014917-ca42(커밋 848f775)는 통합 브랜치에 합쳐졌다가(1582556) "checks fail (3 failing)" 으로 되돌려졌다(119ac9b).
- 통합 작업 트리의 ctest 로그(`D:\workspace_cpp\nvr\.harness-worktrees\f-20261024-002920-8040-int\build\check\Testing\Temporary\LastTest.log`, 02:49–03:00, 350개)를 읽어 보니 실패 3건은 모두 서버 시험이다:
  - `ClusterTest.PromotesWhenActiveStopsAndWitnessVisible` — cluster_test.cpp:275 승격 시간 195ms < 700ms
  - `ClusterTest.OldActiveStepsDownOnHigherEpoch` — cluster_test.cpp:318–323
  - `Ingest.ReconnectsAfterPublisherRestartWithCachedSessionAndKeepsRecording`
  - 같은 실행에서 이 카드의 19개 시험은 모두 `[ OK ]`.
- 그래서 848f775 의 파일 11개를 `git show 848f775:<path> > <path>` 로 그대로 되살렸다(DECISIONS 10). 서버 시험은 이 카드가 고칠 수 없는 경로다.

## 진행
- [x] `src/net/rest_client.h/.cpp` — ApiError · ApiResult · RestClient(setBaseUrl/token/timeoutMs(기본 10000)/request/get/post/put/del) · signals unauthorized · connectionLost · notActive · setAuthRecovery 훅 · normalizedBaseUrl
- [x] `src/net/sse_client.h/.cpp` — SseEvent · SseClient(Accept text/event-stream · Bearer · Last-Event-ID · event/data 여러 줄/id/주석 · 1→2→5초 재접속 · 404 면 멈춤)
- [x] `src/net/session_manager.h/.cpp` — MediaEndpoint · SessionManager(login 후보 순회 · nodes.json · SSE · 장애 조치 · 401 조용한 재로그인 · fetchMediaEndpoint · reportConnectionLost). 진행 중 요청 정책은 헤더 머리 주석에 문서화.
- [x] `src/net/rest_layout_remote.h/.cpp` — RestLayoutRemote(ILayoutRemote): GET/PUT /api/v1/me/layout + If-Match, Ok/Conflict/Offline/Error, online()=Online, onlineChanged
- [x] `tests/support/fake_http_server.h/.cpp` — `nvr::client::test::FakeHttpServer`
- [x] `tests/net/net_test.cpp` — 19개 시험
- [x] 이 작업 트리에서 전체 scripts/check.ps1 — 결과는 "검증"

## 동작 요약(새로 오는 사람용)
- 장애 조치 계기: rest_ 의 connectionLost(http_status 0 — 연결 실패 · 시간 초과) · notActive(503 not_active) · SSE disconnected · reportConnectionLost. Online 일 때만 시작 → Reconnecting → 후보(role active → 목록 순 → 처음 준 주소)를 auth_(로그인 전용 RestClient)로 차례로 로그인 → 성공하면 토큰 · 노드 갱신, SSE 재시작, Online, (주소가 바뀌었으면) failedOver, sessionRestored. 한 바퀴 실패 → 1→2→5초 백오프 반복. LoggedOut 으로는 logout() 과 401 거절 때만 간다(DECISIONS 3).
- 401: RestClient 가 AuthRecovery 훅으로 요청을 SessionManager 에 맡김 → 같은 자격 증명으로 url_ 에 로그인(Refresh, 상태 그대로 Online) → 붙잡아 둔 요청을 새 토큰으로 한 번 다시 보냄. 재로그인이 연결 실패면 장애 조치로 넘어가고 붙잡힌 요청은 "offline" 오류.
- gen_ 은 login · logout · 장애 조치 시작마다 올려 늦게 온 로그인 응답을 버린다.
- Windows 에서 닫힌 localhost 포트로의 연결은 거절까지 2~4초 걸린다 → 죽은 노드를 먼저 시도하는 시험은 waitFor 를 15~30초로 둔다.

## FakeHttpServer 사용법(c11 도 씀)
`FakeHttpServer s; s.listen(); s.url()` · `s.route("POST", "/api/v1/auth/login", [](const FakeHttpServer::Request& r) { return FakeHttpServer::Response::json(200, {...}); })` (prefix=true 면 접두 일치, 나중에 더한 라우트가 먼저) · `Response::error(status, code, message)` · `Response::sseStream()` 후 `pushSse(event, json, id)`/`pushSseRaw(bytes)`/`sseClientCount()`/`dropSseClients()` · `Response.delay_ms` 로 늦은 응답 · `requests()` / `requests(method, path)` / `clearRequests()` · `close()`(듣기 멈춤 + 모든 연결 끊음) / `restart()`(같은 포트). Request: method · path(쿼리 제외) · query(QUrlQuery) · headers(소문자 키) · body · header(name) · json().

## 시험(tests/net/net_test.cpp, 대상 nvr_client_net_test)
RestClient.BearerJsonBodyAndHeaders · ErrorFormatAndBadJson · TimeoutAndConnectionLost · UnauthorizedSignal /
Session.LoginSkipsDeadServerAndRemembersNodes · LoginFailureKeepsServerMessage · LoginAllDeadFailsWithNetwork · FailoverToNodeBWithoutLoggingOut · FailoverRetriesWithBackoffUntilANodeReturns · NotActive503StartsFailover · ReportConnectionLostOnSameNodeRestoresWithoutNotice · SilentReloginOn401AndRetryOnce · ForwardsSseEvents /
Sse.MultiLineDataCommentsAndIds · ReconnectsWithLastEventId · MissingEndpointStopsQuietly /
MediaEndpointTest.TicketFromServer · FallbackWhenServerLacksEndpoint /
RestLayoutRemoteTest.OkConflictOfflineAndIfMatch

## 검증(이 세션에서 돌린 것)
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`(처음부터 구성 · 빌드) → 종료 코드 8, "99% tests passed, 1 tests failed out of 348"(비활성 2개 별도). 빌드 로그에 `warning C` · `error C` 0건.
  - 이 카드의 19개(#103–#121)는 모두 Passed.
  - 앞서 통합에서 실패한 ClusterTest 2건 · Ingest 1건은 이번에는 Passed.
  - 실패 1건은 c3 의 `LocalResourceSampler.RealSamples`(sysmon_test.cpp:73, "updated 0회", 136초 걸림 — 그때 PC 부하가 컸다). 같은 빌드로 `nvr_client_sysmon_test.exe --gtest_filter=LocalResourceSampler.RealSamples` 를 혼자 다시 돌리면 2.8초에 PASSED. 이 카드와 무관하며 고칠 수 없는 경로(tests/sysmon)다.
- 실행 환경: PATH 에 `D:\workspace_cpp\nvr-deps\ffmpeg\bin` · `nvr-deps\Qt\6.*\msvc2022_64\bin`, QT_QPA_PLATFORM=offscreen.

## 남은 일
- 이 카드 범위 안에서는 없음. 서버의 `GET /api/v1/events/stream` 은 아직 없다(서버 카드 몫) — 지금은 404 를 받고 SSE 를 멈춘다(DECISIONS 4).
- c11: SessionManager · RestLayoutRemote 를 만들고 failedOver/sessionRestored 를 상태 표시줄 · 라이브 재개에 잇는다. Media 끊김은 reportConnectionLost.
