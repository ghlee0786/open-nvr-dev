// src/net 시험 — REST 오류 형식 · 로그인 · 장애 조치 · 조용한 재로그인 · nodes.json · SSE · media-endpoint · 레이아웃 원격
#include <memory>
#include <optional>

#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include "common/json_util.h"
#include "common/paths.h"
#include "net/rest_client.h"
#include "net/rest_layout_remote.h"
#include "net/session_manager.h"
#include "net/sse_client.h"
#include "net/tls_trust.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using namespace nvr::client::net;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using State = SessionManager::State;
using Response = FakeHttpServer::Response;

namespace {

const QString kPassword = QStringLiteral("비밀번호-Secret#1");

// 시험 하나 = 노드 A · B 두 개. 각 노드의 로그인 응답은 자기를 active 로, 다른 쪽을 standby 로 알린다.
struct Cluster {
  FakeHttpServer a, b;
  int logins_a = 0, logins_b = 0;
  int resumes_a = 0, resumes_b = 0;
  bool resume_unknown = false;  // 재개를 모르는 세션으로 거절(세션이 복제되기 전의 장애)
  QList<QByteArray> dead_tokens;  // "Bearer …" — 서버가 끝낸 세션
  bool server_locked = false;

  Cluster() {
    test::tempDataDir();  // 시험마다 새 nodes.json
    EXPECT_TRUE(a.listen());
    EXPECT_TRUE(b.listen());
    setup(a, "A", logins_a, resumes_a);
    setup(b, "B", logins_b, resumes_b);
  }
  json nodes(const QString& active) const {
    auto node = [&](const FakeHttpServer& s, const char* id, const char* media) {
      return json{{"id", id}, {"url", s.url().toString().toStdString()}, {"media", media},
                  {"role", active == id ? "active" : "standby"}};
    };
    return json::array({node(a, "A", "tls://127.0.0.1:7555"), node(b, "B", "")});
  }
  void setup(FakeHttpServer& s, const char* id, int& logins, int& resumes) {
    const QString name = QString::fromLatin1(id);
    s.route("POST", "/api/v1/auth/login", [this, name, &logins](const FakeHttpServer::Request& r) {
      const json in = r.json();
      if (in.value("password", "") != kPassword.toStdString())
        return Response::error(401, "unauthorized", QStringLiteral("사용자 이름 또는 비밀번호가 틀렸다"));
      ++logins;
      const std::string token = QStringLiteral("tok-%1-%2").arg(name).arg(logins).toStdString();
      return Response::json(200, {{"token", token},
                                  {"resume_secret", "sec-" + token},
                                  {"user", {{"id", "u1"}, {"username", in.value("user", "")}}},
                                  {"permissions", {"layout.publish"}},
                                  {"cluster", {{"nodes", nodes(name)}}}});
    });
    s.route("POST", "/api/v1/auth/resume", [this, name, &resumes](const FakeHttpServer::Request& r) {
      const json in = r.json();
      const std::string token = in.value("token", "");
      if (resume_unknown || token.empty() || in.value("resume_secret", "") != "sec-" + token)
        return Response::json(401, {{"error", {{"code", "reauth_required"}, {"message", "세션을 모른다"}, {"details", {{"reason", "session_unknown"}}}}}});
      ++resumes;
      const std::string next = QStringLiteral("tok-%1-r%2").arg(name).arg(resumes).toStdString();
      return Response::json(200, {{"token", next},
                                  {"resume_secret", "sec-" + next},
                                  {"user", {{"id", "u1"}, {"username", "admin"}}},
                                  {"permissions", {"layout.publish"}},
                                  {"cluster", {{"nodes", nodes(name)}}}});
    });
    s.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
    // 서버처럼 — 토큰이 살아 있으면 200(잠겼으면 423), 아니면 401
    s.route("GET", "/api/v1/me", [this](const FakeHttpServer::Request& r) {
      if (dead_tokens.contains(r.header("Authorization"))) return Response::error(401, "unauthorized", QStringLiteral("끝난 세션"));
      if (server_locked) return Response::error(423, "session_locked", QStringLiteral("세션이 잠겼다"));
      return Response::json(200, {{"user", {{"id", "u1"}}}});
    });
    s.route("GET", "/api/v1/ping", [](const auto&) { return Response::json(200, {{"pong", true}}); });
  }
};

QList<State> states(const QSignalSpy& spy) {
  QList<State> out;
  for (const auto& args : spy) out.push_back(args.at(0).value<State>());
  return out;
}

std::optional<ApiResult> call(RestClient* rest, const QByteArray& method, const QString& path,
                              std::optional<json> body = std::nullopt, RestClient::Headers headers = {}) {
  std::optional<ApiResult> out;
  rest->request(method, path, std::move(body), [&](ApiResult r) { out = std::move(r); }, std::move(headers));
  EXPECT_TRUE(waitFor([&] { return out.has_value(); }, 15000));
  return out;
}

void loginTo(SessionManager& sm, const QStringList& urls) {
  sm.login(urls, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Online; }, 20000));  // 죽은 후보는 Windows 에서 몇 초 걸린다
}

}  // namespace

// ---- RestClient ----

TEST(RestClient, BearerJsonBodyAndHeaders) {
  FakeHttpServer s;
  ASSERT_TRUE(s.listen());
  s.route("POST", "/api/v1/echo", [](const FakeHttpServer::Request& r) {
    return Response::json(201, {{"got", r.json()}, {"q", r.query.queryItemValue("x").toStdString()}});
  });
  RestClient rest;
  rest.setBaseUrl(QUrl(s.url().toString() + "/"));
  rest.setToken("abc");
  auto r = call(&rest, "POST", "/api/v1/echo?x=1", std::make_optional<json>(json{{"이름", "카메라"}}), {{"X-Test", "yes"}});
  ASSERT_TRUE(r);
  EXPECT_TRUE(r->ok);
  EXPECT_EQ(r->status, 201);
  EXPECT_EQ(r->body["got"]["이름"], "카메라");
  EXPECT_EQ(r->body["q"], "1");
  const auto req = s.requests("POST", "/api/v1/echo").value(0);
  EXPECT_EQ(req.header("Authorization"), "Bearer abc");
  EXPECT_TRUE(req.header("content-type").startsWith("application/json"));
  EXPECT_EQ(req.header("X-Test"), "yes");
}

TEST(RestClient, ErrorFormatAndBadJson) {
  FakeHttpServer s;
  ASSERT_TRUE(s.listen());
  s.route("GET", "/forbidden", [](const auto&) {
    return Response::error(403, "forbidden", QStringLiteral("이 카메라의 live 권한이 없다"));
  });
  s.route("GET", "/html", [](const auto&) {
    Response r;
    r.body = "<html>안녕</html>";
    return r;
  });
  RestClient rest;
  rest.setBaseUrl(s.url());
  QSignalSpy lost(&rest, &RestClient::connectionLost);
  auto r = call(&rest, "GET", "/forbidden");
  ASSERT_TRUE(r);
  EXPECT_FALSE(r->ok);
  EXPECT_EQ(r->error.http_status, 403);
  EXPECT_EQ(r->error.code, "forbidden");
  EXPECT_EQ(r->error.message, QStringLiteral("이 카메라의 live 권한이 없다"));
  r = call(&rest, "GET", "/html");
  ASSERT_TRUE(r);
  EXPECT_FALSE(r->ok);
  EXPECT_EQ(r->error.code, "bad_json");
  EXPECT_EQ(r->error.http_status, 200);
  // 형식이 없는 404 — 경로가 없을 때 서버가 준 오류 그대로
  r = call(&rest, "GET", "/nothing");
  ASSERT_TRUE(r);
  EXPECT_EQ(r->error.code, "not_found");
  EXPECT_EQ(lost.count(), 0);
}

TEST(RestClient, TimeoutAndConnectionLost) {
  FakeHttpServer s;
  ASSERT_TRUE(s.listen());
  s.route("GET", "/slow", [](const auto&) {
    auto r = Response::json(200, json::object());
    r.delay_ms = 3000;
    return r;
  });
  RestClient rest;
  rest.setBaseUrl(s.url());
  rest.setTimeoutMs(200);
  QSignalSpy lost(&rest, &RestClient::connectionLost);
  QElapsedTimer t;
  t.start();
  auto r = call(&rest, "GET", "/slow");
  ASSERT_TRUE(r);
  EXPECT_LT(t.elapsed(), 2000);
  EXPECT_EQ(r->error.http_status, 0);
  EXPECT_EQ(r->error.code, "timeout");
  EXPECT_EQ(lost.count(), 1);

  s.close();
  rest.setTimeoutMs(10000);  // Windows 는 닫힌 포트로의 연결 거절에도 2초쯤 걸린다
  r = call(&rest, "GET", "/slow");
  ASSERT_TRUE(r);
  EXPECT_EQ(r->error.http_status, 0);
  EXPECT_EQ(r->error.code, "network");
  EXPECT_EQ(lost.count(), 2);
}

TEST(RestClient, UnauthorizedSignal) {
  FakeHttpServer s;
  ASSERT_TRUE(s.listen());
  s.route("GET", "/me", [](const auto&) { return Response::error(401, "unauthorized", QStringLiteral("로그인이 필요하다")); });
  RestClient rest;
  rest.setBaseUrl(s.url());
  QSignalSpy unauth(&rest, &RestClient::unauthorized);
  auto r = call(&rest, "GET", "/me");
  ASSERT_TRUE(r);
  EXPECT_EQ(r->error.code, "unauthorized");
  EXPECT_EQ(unauth.count(), 1);
}

// ---- SessionManager: 로그인 ----

TEST(Session, LoginSkipsDeadServerAndRemembersNodes) {
  Cluster c;
  FakeHttpServer dead;
  ASSERT_TRUE(dead.listen());
  dead.close();
  SessionManager sm;
  QSignalSpy logged(&sm, &SessionManager::loggedIn);
  loginTo(sm, {dead.url().toString(), c.a.url().toString()});
  EXPECT_EQ(logged.count(), 1);
  EXPECT_EQ(sm.activeUrl(), c.a.url());
  EXPECT_EQ(sm.activeNodeId(), "A");
  EXPECT_EQ(sm.nodes().size(), 2);
  EXPECT_EQ(sm.loginInfo().user.username, "admin");
  EXPECT_TRUE(sm.hasGlobalPermission("layout.publish"));
  EXPECT_FALSE(sm.hasGlobalPermission("user.manage"));
  EXPECT_EQ(sm.rest()->token(), "tok-A-1");

  // 로그인 뒤 요청은 Bearer 토큰을 싣는다
  auto r = call(sm.rest(), "GET", "/api/v1/ping");
  ASSERT_TRUE(r && r->ok);
  EXPECT_EQ(c.a.requests("GET", "/api/v1/ping").value(0).header("Authorization"), "Bearer tok-A-1");
  EXPECT_EQ(c.a.requests("POST", "/api/v1/auth/login").value(0).json().value("user", ""), "admin");

  // nodes.json — 노드 목록만, 비밀번호 · 토큰 없음
  QFile f(appDataDir() + "/nodes.json");
  ASSERT_TRUE(f.open(QIODevice::ReadOnly));
  const QByteArray bytes = f.readAll();
  auto j = parseJson(bytes);
  ASSERT_TRUE(j);
  EXPECT_EQ((*j)["version"], 2);  // S0 — 판 표시 없는 옛 파일은 읽지 않는다
  ASSERT_EQ((*j)["nodes"].size(), 2u);
  EXPECT_EQ((*j)["nodes"][1]["url"], c.b.url().toString().toStdString());
  EXPECT_EQ((*j)["nodes"][0]["media"], "tls://127.0.0.1:7555");
  EXPECT_EQ((*j)["nodes"][0]["role"], "active");
  EXPECT_FALSE(bytes.contains(kPassword.toUtf8()));
  EXPECT_FALSE(bytes.contains("tok-A"));
  EXPECT_FALSE(bytes.contains("password"));

  sm.logout();
  EXPECT_EQ(sm.state(), State::LoggedOut);
  EXPECT_TRUE(sm.rest()->token().isEmpty());
  EXPECT_TRUE(waitFor([&] { return c.a.requests("POST", "/api/v1/auth/logout").size() == 1; }));

  // 다음 실행: 기억한 노드는 그 사이트 로그인에만(S0 · N5) — 적은 주소가 저장한 목록(A · B)에 없으면 다른 사이트로 보고
  // A 에 로그인 요청(비밀번호)을 보내지 않는다. 같은 사이트의 장애 조치 후보는 TlsTest.RememberedNodesOnlyJoinTheirOwnSite 가 잰다.
  SessionManager next;
  QSignalSpy failed(&next, &SessionManager::loginFailed);
  next.login({dead.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return failed.count() == 1; }, 20000));
  EXPECT_EQ(next.state(), State::LoggedOut);
  EXPECT_EQ(c.a.requests("POST", "/api/v1/auth/login").size(), 1);  // 앞의 첫 로그인 한 번뿐
}

TEST(Session, LoginFailureKeepsServerMessage) {
  Cluster c;
  SessionManager sm;
  QSignalSpy failed(&sm, &SessionManager::loginFailed);
  sm.login({c.a.url().toString(), c.b.url().toString()}, "admin", "틀림");
  ASSERT_TRUE(waitFor([&] { return failed.count() == 1; }));
  const auto e = failed.at(0).at(0).value<ApiError>();
  EXPECT_EQ(e.http_status, 401);
  EXPECT_EQ(e.code, "unauthorized");
  EXPECT_EQ(e.message, QStringLiteral("사용자 이름 또는 비밀번호가 틀렸다"));
  EXPECT_EQ(sm.state(), State::LoggedOut);
  EXPECT_EQ(c.b.requests().size(), 0);  // 자격 증명 거절은 다른 노드에 묻지 않는다
}

TEST(Session, LoginAllDeadFailsWithNetwork) {
  test::tempDataDir();
  FakeHttpServer dead;
  ASSERT_TRUE(dead.listen());
  dead.close();
  SessionManager sm;
  QSignalSpy failed(&sm, &SessionManager::loginFailed);
  sm.login({dead.url().toString()}, "admin", kPassword);
  ASSERT_TRUE(waitFor([&] { return failed.count() == 1; }, 20000));
  EXPECT_EQ(failed.at(0).at(0).value<ApiError>().code, "network");
  EXPECT_EQ(sm.state(), State::LoggedOut);
}

// ---- 장애 조치 ----

// U-046 카드 3(SB5 · PRD R7.7 노드 발견): 끊기면 아는 노드에 GET /cluster/whois 를 묻고, state=active 이면서 아는 가장 큰
// epoch 이상인 노드에만 재개한다. 고립된 옛 Active(작은 epoch)가 아직 active 라고 답하고 재개를 받아 주더라도 붙지 않는다.
namespace {
void whois(FakeHttpServer& s, const char* node, const char* state, int epoch) {
  s.route("GET", "/api/v1/cluster/whois", [node, state, epoch](const auto&) {
    return Response::json(200, {{"node", node}, {"state", state}, {"epoch", epoch}, {"versions", json::object()}});
  });
}
}  // namespace

TEST(Session, WhoisPicksHighestEpochActiveNotIsolatedOldActive) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  QSignalSpy over(&sm, &SessionManager::failedOver);
  QSignalSpy restored(&sm, &SessionManager::sessionRestored);
  // A 는 고립된 옛 Active(epoch 7) — 아직 active 라고 답하고 재개도 받는다. B 가 새 Active(epoch 8)
  whois(c.a, "A", "active", 7);
  whois(c.b, "B", "active", 8);
  sm.reportConnectionLost(QStringLiteral("SSE 무수신"));
  ASSERT_TRUE(waitFor([&] { return restored.count() == 1; }, 20000));
  EXPECT_EQ(sm.activeNodeId(), "B");
  EXPECT_EQ(c.resumes_a, 0);  // 후보 순서는 A 가 먼저지만 옛 Active 에는 재개를 보내지 않는다
  EXPECT_EQ(c.resumes_b, 1);
  EXPECT_FALSE(c.a.requests("GET", "/api/v1/cluster/whois").isEmpty());
  ASSERT_EQ(over.count(), 1);

  // B 가 죽었다 — A 는 여전히 epoch 7 의 active 라고 답하지만 아는 가장 큰 epoch(8)보다 작다 → 붙지 않고 다시 묻는다
  c.b.close();
  sm.reportConnectionLost(QStringLiteral("SSE 무수신"));
  ASSERT_TRUE(waitFor([&] { return c.a.requests("GET", "/api/v1/cluster/whois").size() >= 3; }, 15000));  // 1초마다 다시 묻는다
  EXPECT_EQ(sm.state(), State::Reconnecting);
  EXPECT_EQ(c.resumes_a, 0);
  // A 가 epoch 9 로 승격 → 붙는다
  whois(c.a, "A", "active", 9);
  ASSERT_TRUE(waitFor([&] { return restored.count() == 2; }, 15000));
  EXPECT_EQ(sm.activeNodeId(), "A");
  EXPECT_EQ(c.resumes_a, 1);
}

// U-046 카드 3(SB5 컷 5 · PRD R12.4 SSE cluster): 수동 전환(switchover) · 격리로 지금 노드가 active 에서 내려가면(SSE cluster 의
// state 가 active 가 아님) 쓰기에서 503 이 날 때까지 기다리지 않고 새 Active 로 옮긴다(whois → 재개). 내 노드가 active 인
// 이벤트(peer_down 등)로는 옮기지 않는다.
TEST(Session, SwitchoverStepDownMovesToNewActive) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  ASSERT_TRUE(waitFor([&] { return c.a.sseClientCount() == 1; }));
  QSignalSpy restored(&sm, &SessionManager::sessionRestored);
  whois(c.a, "A", "active", 8);
  whois(c.b, "B", "standby", 8);
  c.a.pushSse("cluster", {{"state", "active"}, {"epoch", 8}, {"active_node", "A"}, {"event", "peer_down"}, {"peer", "B"}});
  QTest::qWait(1500);
  EXPECT_EQ(sm.state(), State::Online);
  EXPECT_EQ(restored.count(), 0);
  EXPECT_EQ(c.resumes_a + c.resumes_b, 0);
  // 수동 전환 — A 는 Standby(epoch 9 를 본 뒤), B 가 epoch 9 의 Active
  whois(c.a, "A", "standby", 9);
  whois(c.b, "B", "active", 9);
  c.a.pushSse("cluster", {{"state", "standby"}, {"epoch", 9}, {"active_node", "B"}, {"event", "switchover"}});
  ASSERT_TRUE(waitFor([&] { return restored.count() == 1; }, 15000));
  EXPECT_EQ(sm.activeNodeId(), "B");
  EXPECT_EQ(c.resumes_a, 0);
  EXPECT_EQ(c.resumes_b, 1);
}

// t183 fda3 리뷰 MINOR 1: 화면이 잠긴 동안의 장애 조치(probe)도 노드 발견으로 거른다 — 수동 전환으로 Standby 로 내려간 옛 노드가
// 세션을 알고(복제) /me 에 답하더라도 다시 붙지 않고 새 Active 로 같은 세션을 잇는다(비밀번호 로그인 없음).
TEST(Session, LockedStepDownProbesNewActiveNotOldNode) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  c.server_locked = true;  // 두 노드 모두 이 세션을 안다 — /me 423 session_locked
  ASSERT_TRUE(waitFor([&] { return c.a.sseClientCount() == 1; }));
  QSignalSpy restored(&sm, &SessionManager::sessionRestored);
  whois(c.a, "A", "standby", 9);
  whois(c.b, "B", "active", 9);
  c.a.pushSse("cluster", {{"state", "standby"}, {"epoch", 9}, {"active_node", "B"}, {"event", "switchover"}});
  ASSERT_TRUE(waitFor([&] { return restored.count() == 1; }, 15000));
  EXPECT_EQ(sm.activeUrl(), c.b.url());
  EXPECT_EQ(sm.rest()->token(), "tok-A-1");  // 같은 세션
  EXPECT_EQ(c.logins_a + c.logins_b, 1);
  EXPECT_TRUE(c.a.requests("GET", "/api/v1/me").isEmpty());  // 내려간 A 에는 묻지 않는다
}

// t183 f498 리뷰 MINOR 1: 노드 발견은 지금 노드가 닿지 않으면 단절 시각을 켜고, 다시 답하면(Standby 로 돌아옴) 끈다(probe 와 같게).
// 끄지 않으면 묵은 단절 시각 때문에 승격 유예가 지난 것으로 보여, Standby 로 알던 노드의 401 을 세어 잠긴 세션을 잘못 끝낸다.
TEST(Session, DiscoverClearsHomeLostWhenHomeAnswersAgain) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  sm.setPromotionGraceMs(500);
  c.b.route("GET", "/api/v1/me", [](const auto&) { return Response::error(401, "unauthorized", QStringLiteral("모르는 토큰")); });
  c.a.close();  // 한 바퀴: A 에 닿지 않음 → 단절 시각 켬
  ASSERT_TRUE(waitFor([&] { return !c.b.requests("GET", "/api/v1/me").isEmpty(); }, 20000));
  // A 가 Standby 로 돌아오고 B 가 새 Active — A 가 whois 에 답했으니 단절 시각을 끈다. B 는 로그인 때 standby 로 알던 노드라
  // 그 401 은 승격 유예가 지나야만 센다 — A 가 답하는 동안에는 세지 않는다
  whois(c.a, "A", "standby", 9);
  whois(c.b, "B", "active", 9);
  ASSERT_TRUE(c.a.restart());
  const qsizetype asked = c.b.requests("GET", "/api/v1/me").size();
  ASSERT_TRUE(waitFor([&] { return c.b.requests("GET", "/api/v1/me").size() >= asked + 2; }, 20000));
  EXPECT_FALSE(sm.sessionEnded());
}

// whois 가 없는 서버(단일 서버 · HA 구성 아님 — 404)는 지금처럼 후보 순서대로 재개한다
TEST(Session, WithoutWhoisFallsBackToCandidateOrder) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  QSignalSpy restored(&sm, &SessionManager::sessionRestored);
  sm.reportConnectionLost(QStringLiteral("Media 응답 없음"));
  ASSERT_TRUE(waitFor([&] { return restored.count() == 1; }, 20000));
  EXPECT_EQ(sm.activeNodeId(), "A");
  EXPECT_EQ(c.resumes_a, 1);
  EXPECT_FALSE(c.a.requests("GET", "/api/v1/cluster/whois").isEmpty());  // 먼저 물어보고(404) 순서대로
}

TEST(Session, FailoverToNodeBWithoutLoggingOut) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  ASSERT_TRUE(waitFor([&] { return c.a.sseClientCount() == 1; }));
  QSignalSpy st(&sm, &SessionManager::stateChanged);
  QSignalSpy over(&sm, &SessionManager::failedOver);
  QSignalSpy restored(&sm, &SessionManager::sessionRestored);

  c.a.close();  // 노드 A 장애 — SSE 끊김 · REST 연결 실패
  // A(active)부터 다시 시도하는데 Windows 는 닫힌 포트의 연결 거절에도 몇 초 걸린다
  ASSERT_TRUE(waitFor([&] { return restored.count() == 1; }, 20000));
  EXPECT_EQ(sm.state(), State::Online);
  EXPECT_EQ(states(st), (QList<State>{State::Reconnecting, State::Online}));
  ASSERT_EQ(over.count(), 1);
  EXPECT_EQ(over.at(0).at(0).toString(), "B");
  EXPECT_EQ(over.at(0).at(1).toUrl(), c.b.url());
  EXPECT_EQ(over.at(0).at(2).toString(), QStringLiteral("노드 B(Active) 로 전환됨"));
  EXPECT_EQ(sm.activeNodeId(), "B");
  // 같은 세션 재개(PRD R7.7) — 비밀번호 로그인 없이 토큰 + resume_secret 으로, 새 토큰 · 새 secret 을 받는다
  EXPECT_EQ(sm.rest()->token(), "tok-B-r1");
  EXPECT_TRUE(c.b.requests("POST", "/api/v1/auth/login").isEmpty());
  ASSERT_EQ(c.b.requests("POST", "/api/v1/auth/resume").size(), 1);
  const json sent = c.b.requests("POST", "/api/v1/auth/resume").value(0).json();
  EXPECT_EQ(sent.value("token", ""), "tok-A-1");
  EXPECT_EQ(sent.value("resume_secret", ""), "sec-tok-A-1");
  EXPECT_FALSE(sent.contains("password"));
  EXPECT_TRUE(waitFor([&] { return c.b.sseClientCount() == 1; }));  // SSE 도 B 로 옮김

  auto r = call(sm.rest(), "GET", "/api/v1/ping");
  ASSERT_TRUE(r && r->ok);
  EXPECT_EQ(c.b.requests("GET", "/api/v1/ping").value(0).header("Authorization"), "Bearer tok-B-r1");
}

// U-046 카드 2a: 재개가 401 reauth_required(세션이 복제되기 전의 장애 · 폐기)면 비밀번호로 몰래 새 세션을 만들지 않는다 —
// 로그아웃하지 않고(레이아웃 유지) 세션 끝남으로 두어 화면이 재인증 카드(비밀번호)를 띄운다
TEST(Session, FailoverResumeRejectedEndsSessionWithoutPasswordLogin) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  ASSERT_TRUE(waitFor([&] { return c.a.sseClientCount() == 1; }));
  QSignalSpy st(&sm, &SessionManager::stateChanged);
  c.resume_unknown = true;
  c.a.close();
  ASSERT_TRUE(waitFor([&] { return sm.sessionEnded(); }, 20000));
  EXPECT_EQ(sm.state(), State::Reconnecting);
  EXPECT_FALSE(states(st).contains(State::LoggedOut));
  EXPECT_GE(c.b.requests("POST", "/api/v1/auth/resume").size(), 1);
  EXPECT_TRUE(c.b.requests("POST", "/api/v1/auth/login").isEmpty());
  EXPECT_EQ(c.logins_b, 0);
}

TEST(Session, FailoverRetriesWithBackoffUntilANodeReturns) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  QSignalSpy st(&sm, &SessionManager::stateChanged);
  QSignalSpy restored(&sm, &SessionManager::sessionRestored);
  ASSERT_TRUE(waitFor([&] { return c.a.sseClientCount() == 1; }));  // 끊김은 열린 SSE 로 알아챈다
  c.a.close();
  c.b.close();
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Reconnecting; }, 20000));
  QTest::qWait(1500);  // 한 바퀴 실패 → 1초 쉬고 다시 한 바퀴 실패 → 2초 대기 중
  EXPECT_EQ(sm.state(), State::Reconnecting);
  ASSERT_TRUE(c.b.restart());
  ASSERT_TRUE(waitFor([&] { return restored.count() == 1; }, 30000));
  EXPECT_EQ(sm.activeUrl(), c.b.url());
  EXPECT_FALSE(states(st).contains(State::LoggedOut));
}

// 잠긴 동안(PRD R7.7 · R8.6): 끊겨도 저장한 비밀번호로 새 세션을 만들지 않는다 — 같은 토큰이 살아 있으면(잠긴 채 423 포함) 그대로 잇는다
TEST(Session, LockedReconnectKeepsSameSessionWithoutPassword) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  QSignalSpy restored(&sm, &SessionManager::sessionRestored);
  sm.setLocked(true);
  c.server_locked = true;
  ASSERT_TRUE(waitFor([&] { return c.a.sseClientCount() == 1; }));
  c.a.close();
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Reconnecting; }, 15000));
  QTest::qWait(3000);  // B 는 살아 있다 — 전에는 여기서 B 에 새 로그인했다
  EXPECT_EQ(c.logins_b, 0);
  ASSERT_TRUE(c.a.restart());
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Online; }, 20000));
  EXPECT_EQ(restored.count(), 1);
  EXPECT_EQ(sm.rest()->token(), "tok-A-1");
  EXPECT_FALSE(sm.sessionEnded());
  EXPECT_EQ(c.logins_a + c.logins_b, 1);
  ASSERT_TRUE(waitFor([&] { return c.a.sseClientCount() == 1; }, 15000));  // 알람(SSE)이 다시 온다
  for (const FakeHttpServer* s : {&c.a, &c.b})
    for (const auto& r : s->requests("GET", "/api/v1/me")) EXPECT_TRUE(r.body.isEmpty());
}

// 다른 노드가 같은 세션을 알면(복제) 그 노드로 잇는다
TEST(Session, LockedFailoverToNodeThatKnowsTheSession) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  c.b.route("GET", "/api/v1/me", [](const auto&) { return Response::error(423, "session_locked", QStringLiteral("세션이 잠겼다")); });
  c.a.close();
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Online && sm.activeUrl() == c.b.url(); }, 20000));
  EXPECT_EQ(sm.rest()->token(), "tok-A-1");
  EXPECT_EQ(c.logins_a + c.logins_b, 1);
}

// 세션이 복제되지 않는 이중화(K1): 잠긴 채 Active 가 죽고 다른 노드는 토큰을 모른다(401) — 닿은 노드가 모두 401 이면 세션이 끝난 것으로
// 보고 해제 칸에서 입력한 비밀번호로 그 노드에 새로 로그인한다. 저장한 비밀번호로는 로그인하지 않는다.
TEST(Session, LockedFailoverWhereNoNodeKnowsTheSession) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  sm.setPromotionGraceMs(1500);  // B 는 standby 로 알던 노드 — A 에 닿지 못한 채 유예가 지나야 그 401 을 센다
  c.b.route("GET", "/api/v1/me", [](const auto&) { return Response::error(401, "unauthorized", QStringLiteral("모르는 토큰")); });
  c.a.close();
  ASSERT_TRUE(waitFor([&] { return sm.sessionEnded(); }, 20000));
  EXPECT_EQ(sm.state(), State::Reconnecting);
  EXPECT_EQ(c.logins_b, 0);
  std::optional<ApiError> out;
  sm.unlockWithLogin(kPassword, [&](ApiError e) { out = e; });
  ASSERT_TRUE(waitFor([&] { return out.has_value(); }, 15000));
  EXPECT_TRUE(out->code.isEmpty()) << out->code.toStdString();
  EXPECT_EQ(sm.state(), State::Online);
  EXPECT_EQ(sm.activeUrl(), c.b.url());
  EXPECT_EQ(c.logins_b, 1);
}

// 닿은 노드 가운데 하나라도 401 이 아니면(503 · 500 등) 세션이 끝났다고 보지 않는다. 믿지 못한 노드는 닿은 것으로 세지 않는다.
TEST(Session, LockedSessionEndNeedsEveryReachedNodeToSay401) {
  for (const bool other_untrusted : {false, true}) {
    Cluster c;
    FakeHttpServer extra;  // 로그인 주소로만 아는 세 번째 노드
    ASSERT_TRUE(extra.listen());
    extra.route("GET", "/api/v1/me", [](const auto&) { return Response::error(401, "unauthorized", QStringLiteral("모르는 토큰")); });
    SessionManager sm;
    loginTo(sm, {c.a.url().toString(), extra.url().toString()});
    sm.setLocked(true);
    sm.setPromotionGraceMs(1000);
    if (other_untrusted)
      TlsTrust::instance().trust(TlsTrust::hostPort(QStringLiteral("127.0.0.1"), c.b.port()), QString(QStringLiteral("00:")).repeated(31) + QStringLiteral("00"));
    else
      c.b.route("GET", "/api/v1/me", [](const auto&) { return Response::error(503, "not_active", QStringLiteral("활성 아님")); });
    c.a.close();
    ASSERT_TRUE(waitFor([&] { return sm.state() == State::Reconnecting; }, 15000));
    if (other_untrusted) {
      EXPECT_TRUE(waitFor([&] { return sm.sessionEnded(); }, 15000));  // 믿을 수 있는 닿은 노드(extra)가 모두 401
    } else {
      // 한 바퀴를 두 번 다 돌 때까지(끊긴 a 는 Windows 에서 거부까지 몇 초 걸린다)
      ASSERT_TRUE(waitFor([&] { return extra.requests("GET", "/api/v1/me").size() >= 2; }, 30000));
      EXPECT_FALSE(sm.sessionEnded());
    }
    TlsTrust::instance().reset();
  }
}

// 실제 서버의 Standby 는 GET /me 에 503 이 아니라 401 로 답한다(세션이 복제되지 않음). 잠긴 채 Active 에 잠깐 못 닿아도 그 401 만으로
// 세션이 끝났다고 보지 않는다 — Active 가 돌아오면 같은 세션으로 잇는다(리뷰 M1).
TEST(Session, StandbyUnauthorizedDoesNotEndLockedSession) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  c.b.route("GET", "/api/v1/me", [](const auto&) { return Response::error(401, "unauthorized", QStringLiteral("모르는 토큰")); });
  c.a.close();
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Reconnecting; }, 15000));
  ASSERT_TRUE(waitFor([&] { return c.b.requests("GET", "/api/v1/me").size() >= 2; }, 20000));  // 두 바퀴
  EXPECT_FALSE(sm.sessionEnded());
  ASSERT_TRUE(c.a.restart());
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Online; }, 20000));
  EXPECT_EQ(sm.rest()->token(), "tok-A-1");
  EXPECT_EQ(c.logins_a + c.logins_b, 1);
}

// 그래도 세션이 끝났다고 본 뒤 해제 로그인이 409 session_exists 를 받으면(옛 세션이 살아 있다) 확인을 다시 켜 같은 세션으로 잇는다
TEST(Session, UnlockLoginSessionExistsResumesSameSession) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  sm.setPromotionGraceMs(500);
  c.b.route("GET", "/api/v1/me", [](const auto&) { return Response::error(401, "unauthorized", QStringLiteral("모르는 토큰")); });
  c.a.close();
  ASSERT_TRUE(waitFor([&] { return sm.sessionEnded(); }, 20000));
  ASSERT_TRUE(c.a.restart());
  c.a.route("POST", "/api/v1/auth/login", [](const auto&) {
    return Response::error(409, "session_exists", QStringLiteral("이미 로그인한 세션이 있다"));
  });
  std::optional<ApiError> out;
  sm.unlockWithLogin(kPassword, [&](ApiError e) { out = e; });
  ASSERT_TRUE(waitFor([&] { return out.has_value(); }, 15000));
  EXPECT_EQ(out->code, "session_exists");
  EXPECT_FALSE(sm.sessionEnded());
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Online; }, 20000));
  EXPECT_EQ(sm.rest()->token(), "tok-A-1");
  EXPECT_TRUE(sm.isLocked());  // 잠긴 채로 이어졌다 — 다시 풀어야 한다
}

// 세션 노드가 내 토큰을 401 로 거절해 끝난 경우(다른 단말이 같은 계정으로 force 로그인) — 해제 로그인의 409 는 내 옛 세션이 아니다.
// 다시 잇기를 되풀이하지 않고 세션 끝 그대로 409 를 돌려준다(화면은 force 안내, 재리뷰 N1).
TEST(Session, ReplacedSessionUnlockConflictIsNotResumed) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  c.a.route("GET", "/api/v1/me", [](const auto&) { return Response::error(401, "unauthorized", QStringLiteral("다른 곳에서 로그인해 끝난 세션")); });
  c.a.route("POST", "/api/v1/auth/login", [](const auto&) { return Response::error(409, "session_exists", QStringLiteral("이미 로그인돼 있다")); });
  sm.reportConnectionLost(QStringLiteral("시험"));
  ASSERT_TRUE(waitFor([&] { return sm.sessionEnded(); }, 15000));
  std::optional<ApiError> out;
  sm.unlockWithLogin(kPassword, [&](ApiError e) { out = e; });
  ASSERT_TRUE(waitFor([&] { return out.has_value(); }, 15000));
  EXPECT_EQ(out->code, "session_exists");
  EXPECT_TRUE(sm.sessionEnded());  // 다시 잇기로 바꾸지 않는다
  const auto probes = c.a.requests("GET", "/api/v1/me").size();
  QTest::qWait(2500);
  EXPECT_EQ(c.a.requests("GET", "/api/v1/me").size(), probes);  // 확인을 다시 켜지 않았다
}

// 세는 401(로그인 응답에서 Active 였던 노드) 하나와 503 하나가 같은 바퀴에 섞이면 세션 끝이 아니다(재리뷰 n1)
TEST(Session, CountedUnauthorizedMixedWith503IsNotEnd) {
  Cluster c;
  FakeHttpServer x;
  ASSERT_TRUE(x.listen());
  x.route("GET", "/api/v1/me", [](const auto&) { return Response::error(503, "not_active", QStringLiteral("활성 아님")); });
  // 로그인 응답이 B · X 를 모두 active 로 알린다(낡은 역할 정보)
  c.a.route("POST", "/api/v1/auth/login", [&](const auto&) {
    ++c.logins_a;
    return Response::json(200, {{"token", "tok-A-1"}, {"user", {{"id", "u1"}, {"username", "admin"}}},
                                {"cluster", {{"nodes", json::array({{{"id", "A"}, {"url", c.a.url().toString().toStdString()}, {"role", "standby"}},
                                                                    {{"id", "B"}, {"url", c.b.url().toString().toStdString()}, {"role", "active"}},
                                                                    {{"id", "X"}, {"url", x.url().toString().toStdString()}, {"role", "active"}}})}}}});
  });
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  c.b.route("GET", "/api/v1/me", [](const auto&) { return Response::error(401, "unauthorized", QStringLiteral("모르는 토큰")); });
  c.a.close();
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Reconnecting; }, 15000));
  ASSERT_TRUE(waitFor([&] { return x.requests("GET", "/api/v1/me").size() >= 2; }, 30000));
  EXPECT_FALSE(sm.sessionEnded());
}

// 세션 노드가 다시 답하면(5xx 라도) 단절로 보지 않는다 — 유예가 지나도 다른 노드의 401 을 세지 않는다(재리뷰 n2)
TEST(Session, HomeAnswering5xxKeepsOtherUnauthorizedUncounted) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  sm.setPromotionGraceMs(300);
  c.b.route("GET", "/api/v1/me", [](const auto&) { return Response::error(401, "unauthorized", QStringLiteral("모르는 토큰")); });
  bool home_down = true;
  c.a.route("GET", "/api/v1/me", [&](const auto&) {
    return home_down ? Response::error(503, "audit_full", QStringLiteral("감사 저장소가 가득 참")) : Response::json(200, {{"user", {{"id", "u1"}}}});
  });
  c.a.close();  // 먼저 끊겼다가(단절 시각이 켜짐)
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Reconnecting; }, 15000));
  // a 확인이 끊김으로 실패한 뒤(후보 차례상 b 를 확인했으면 a 는 이미 실패) 다시 켠다 — 단절 시각이 켜진 상태
  ASSERT_TRUE(waitFor([&] { return !c.b.requests("GET", "/api/v1/me").isEmpty(); }, 20000));
  QTest::qWait(400);  // 유예(300ms)가 지나게
  ASSERT_TRUE(c.a.restart());  // 다시 닿지만 GET /me 가 503
  const auto before = c.b.requests("GET", "/api/v1/me").size();
  ASSERT_TRUE(waitFor([&] { return c.b.requests("GET", "/api/v1/me").size() >= before + 2; }, 30000));
  EXPECT_FALSE(sm.sessionEnded());
  home_down = false;
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Online; }, 20000));
}

// 아무 노드에도 닿지 않으면(모두 끊김) 세션이 끝났다고 보지 않고 계속 확인한다
TEST(Session, LockedFailoverKeepsProbingWhenNothingAnswers) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  c.b.close();  // 먼저 — a 가 끊기는 순간 b 가 답하지 않게
  c.a.close();
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Reconnecting; }, 15000));
  QTest::qWait(4000);  // 몇 바퀴(1 · 2초 백오프)
  EXPECT_FALSE(sm.sessionEnded());
  EXPECT_EQ(sm.state(), State::Reconnecting);
}

// 잠긴 동안의 확인(probe)에서 믿지 못한 노드는 장애 조치처럼 경고로 남는다 — 토큰 · 비밀번호는 가지 않는다
TEST(Session, LockedProbeRecordsTrustFailures) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  const QString b = TlsTrust::hostPort(QStringLiteral("127.0.0.1"), c.b.port());
  TlsTrust::instance().trust(b, QString(QStringLiteral("00:")).repeated(31) + QStringLiteral("00"));
  c.a.close();
  ASSERT_TRUE(waitFor([&] { return !sm.trustFailures().isEmpty(); }, 20000));
  EXPECT_EQ(sm.trustFailures()[0].host_port, b);
  EXPECT_EQ(sm.trustFailures()[0].code, QStringLiteral("tls_mismatch"));
  EXPECT_FALSE(sm.sessionEnded());  // 믿지 못한 노드의 답은 세션이 끝났다는 증거가 아니다
  EXPECT_TRUE(c.b.requests().isEmpty());
  TlsTrust::instance().reset();
}

// 잠긴 동안 세션이 끝나면(관리 세션의 유휴 종료 · 강제 로그아웃) 되살리지 않고, 풀 때 입력한 비밀번호로만 새로 로그인한다
TEST(Session, LockedSessionEndWaitsForPassword) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  QSignalSpy failed(&sm, &SessionManager::loginFailed);
  sm.setLocked(true);
  c.dead_tokens << "Bearer tok-A-1";
  c.a.route("GET", "/api/v1/ping", [&](const FakeHttpServer::Request& r) {
    return c.dead_tokens.contains(r.header("Authorization")) ? Response::error(401, "unauthorized", QStringLiteral("끝난 세션"))
                                                             : Response::json(200, {{"pong", true}});
  });
  const auto r = call(sm.rest(), "GET", "/api/v1/ping");  // 401 — 조용한 재로그인을 하지 않는다
  ASSERT_TRUE(r);
  EXPECT_EQ(r->status, 401);
  ASSERT_TRUE(waitFor([&] { return sm.sessionEnded(); }));
  EXPECT_EQ(sm.state(), State::Reconnecting);
  const auto probes = c.a.requests().size() + c.b.requests().size();
  QTest::qWait(2500);
  EXPECT_EQ(c.a.requests().size() + c.b.requests().size(), probes);  // 끝난 토큰을 되풀이해 보내지 않는다
  EXPECT_EQ(c.logins_a + c.logins_b, 1);
  EXPECT_EQ(failed.count(), 0);

  // 틀린 비밀번호 — 잠긴 채 그대로
  std::optional<ApiError> out;
  sm.unlockWithLogin("틀림", [&](ApiError e) { out = e; });
  ASSERT_TRUE(waitFor([&] { return out.has_value(); }, 15000));
  EXPECT_EQ(out->http_status, 401);
  EXPECT_EQ(sm.state(), State::Reconnecting);
  EXPECT_TRUE(sm.sessionEnded());
  EXPECT_TRUE(sm.isLocked());
  EXPECT_EQ(failed.count(), 0);
  // 맞는 비밀번호 — 새 세션
  QSignalSpy restored(&sm, &SessionManager::sessionRestored);
  out.reset();
  sm.unlockWithLogin(kPassword, [&](ApiError e) { out = e; });
  ASSERT_TRUE(waitFor([&] { return out.has_value(); }, 15000));
  EXPECT_TRUE(out->code.isEmpty()) << out->code.toStdString();
  EXPECT_EQ(sm.state(), State::Online);
  EXPECT_FALSE(sm.sessionEnded());
  EXPECT_FALSE(sm.isLocked());
  EXPECT_EQ(restored.count(), 1);
  EXPECT_EQ(c.logins_a, 2);
  EXPECT_EQ(sm.rest()->token(), "tok-A-2");
}

// 잠금이 아니면 전과 같다 — 저장한 자격으로 다른 노드에 다시 로그인한다(위 FailoverToNodeBWithoutLoggingOut 과 같은 길)
TEST(Session, UnlockedAgainFailsOverNormally) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  sm.setLocked(true);
  sm.setLocked(false);
  c.a.close();
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Online && sm.activeUrl() == c.b.url(); }, 20000));
  EXPECT_EQ(c.resumes_b, 1);  // 풀린 뒤의 장애 조치는 세션 재개(U-046 카드 2a — 비밀번호 로그인 아님)
  EXPECT_EQ(c.logins_b, 0);
}

// REST 423 · SSE session locked 는 "서버가 잠근 것 같다" 로 알린다
TEST(Session, LockHintsFromRestAndSse) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  QSignalSpy hint(&sm, &SessionManager::lockHinted);
  c.a.route("GET", "/api/v1/locked", [](const auto&) { return Response::error(423, "session_locked", QStringLiteral("세션이 잠겼다")); });
  c.a.route("POST", "/api/v1/other", [](const auto&) { return Response::error(423, "account_locked", QStringLiteral("계정 잠김")); });
  call(sm.rest(), "POST", "/api/v1/other", std::make_optional<json>(json::object()));
  EXPECT_EQ(hint.count(), 0);
  call(sm.rest(), "GET", "/api/v1/locked");
  EXPECT_EQ(hint.count(), 1);
  ASSERT_TRUE(waitFor([&] { return c.a.sseClientCount() == 1; }));
  c.a.pushSse("session", {{"state", "unlocked"}});
  c.a.pushSse("session", {{"state", "locked"}});
  ASSERT_TRUE(waitFor([&] { return hint.count() == 2; }));
}

TEST(Session, NotActive503StartsFailover) {
  Cluster c;
  c.a.route("PUT", "/api/v1/cameras/x", [](const auto&) {
    return Response::error(503, "not_active", QStringLiteral("이 노드는 활성(active)이 아니라 쓰기를 받지 않는다"));
  });
  // A 가 standby 로 내려갔다 — A 의 로그인 응답이 B 를 active 로 알린다
  c.a.route("POST", "/api/v1/auth/login", [&](const auto&) {
    return Response::json(200, {{"token", "tok-A-x"}, {"resume_secret", "sec-tok-A-x"}, {"cluster", {{"nodes", c.nodes("B")}}}});  // resume_secret: PRD R7.7(U-046 카드 2a)
  });
  SessionManager sm;
  QSignalSpy over(&sm, &SessionManager::failedOver);
  QSignalSpy restored(&sm, &SessionManager::sessionRestored);
  loginTo(sm, {c.a.url().toString()});
  auto r = call(sm.rest(), "PUT", "/api/v1/cameras/x", std::make_optional<json>(json::object()));
  ASSERT_TRUE(r);
  EXPECT_EQ(r->error.code, "not_active");
  // A 의 로그인 응답이 B 를 active 로 알렸으므로 B 를 먼저 시도한다
  ASSERT_TRUE(waitFor([&] { return restored.count() == 1; }));
  EXPECT_EQ(sm.state(), State::Online);
  EXPECT_EQ(sm.activeUrl(), c.b.url());
  ASSERT_EQ(over.count(), 1);
  EXPECT_EQ(over.at(0).at(2).toString(), QStringLiteral("노드 B(Active) 로 전환됨"));
}

TEST(Session, ReportConnectionLostOnSameNodeRestoresWithoutNotice) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  QSignalSpy over(&sm, &SessionManager::failedOver);
  QSignalSpy restored(&sm, &SessionManager::sessionRestored);
  sm.reportConnectionLost(QStringLiteral("Media 응답 없음"));
  EXPECT_EQ(sm.state(), State::Reconnecting);
  ASSERT_TRUE(waitFor([&] { return restored.count() == 1; }));
  EXPECT_EQ(sm.activeUrl(), c.a.url());
  EXPECT_EQ(sm.rest()->token(), "tok-A-r1");  // 토큰은 새로 받는다 — 같은 노드도 세션 재개(U-046 카드 2a), 옛: 재로그인 "tok-A-2"
  EXPECT_EQ(over.count(), 0);
}

TEST(Session, SilentReloginOn401AndRetryOnce) {
  Cluster c;
  c.a.route("GET", "/api/v1/cameras", [](const FakeHttpServer::Request& r) {
    if (r.header("Authorization") == "Bearer tok-A-1")
      return Response::error(401, "unauthorized", QStringLiteral("세션이 끝났다"));
    return Response::json(200, json::array({{{"id", "cam1"}}}));
  });
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  QSignalSpy st(&sm, &SessionManager::stateChanged);
  auto r = call(sm.rest(), "GET", "/api/v1/cameras");
  ASSERT_TRUE(r);
  EXPECT_TRUE(r->ok);
  EXPECT_EQ(r->body[0]["id"], "cam1");
  EXPECT_EQ(c.logins_a, 2);
  EXPECT_EQ(sm.rest()->token(), "tok-A-2");
  const auto reqs = c.a.requests("GET", "/api/v1/cameras");
  ASSERT_EQ(reqs.size(), 2);
  EXPECT_EQ(reqs[1].header("Authorization"), "Bearer tok-A-2");
  EXPECT_EQ(st.count(), 0);  // 상태는 Online 그대로

  // 다시 해도 401 이면 한 번만 재시도하고 그 결과로 끝난다
  c.a.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::error(401, "unauthorized", QStringLiteral("세션이 끝났다"));
  });
  c.a.clearRequests();
  r = call(sm.rest(), "GET", "/api/v1/cameras");
  ASSERT_TRUE(r);
  EXPECT_EQ(r->error.code, "unauthorized");
  EXPECT_EQ(c.a.requests("GET", "/api/v1/cameras").size(), 2);
  EXPECT_EQ(sm.state(), State::Online);
}

// ---- SSE ----

TEST(Sse, MultiLineDataCommentsAndIds) {
  FakeHttpServer s;
  ASSERT_TRUE(s.listen());
  s.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
  SseClient sse;
  sse.setBaseUrl(s.url());
  sse.setToken("tk");
  QSignalSpy ev(&sse, &SseClient::event);
  QSignalSpy conn(&sse, &SseClient::connected);
  sse.start();
  ASSERT_TRUE(waitFor([&] { return conn.count() == 1 && s.sseClientCount() == 1; }));
  const auto req = s.requests("GET", "/api/v1/events/stream").value(0);
  EXPECT_EQ(req.header("Accept"), "text/event-stream");
  EXPECT_EQ(req.header("Authorization"), "Bearer tk");
  EXPECT_TRUE(req.header("Last-Event-ID").isEmpty());

  s.pushSseRaw(": 살아 있음\r\nevent: camera.status\r\nid: 7\r\ndata: {\"camera\":\"c1\",\r\ndata: \"state\":\"online\"}\r\n\r\n");
  s.pushSseRaw("data: 첫 줄\ndata: 둘째 줄\n\n");
  s.pushSse("event.new", {{"type", "motion"}}, "8");
  ASSERT_TRUE(waitFor([&] { return ev.count() == 3; }));
  auto e0 = ev.at(0).at(0).value<SseEvent>();
  EXPECT_EQ(e0.event, "camera.status");
  EXPECT_EQ(e0.id, "7");
  EXPECT_EQ(e0.data, (json{{"camera", "c1"}, {"state", "online"}}));
  auto e1 = ev.at(1).at(0).value<SseEvent>();
  EXPECT_EQ(e1.event, "message");
  EXPECT_EQ(e1.data, json("첫 줄\n둘째 줄"));
  EXPECT_EQ(e1.id, "7");  // id 가 없으면 마지막 id 를 이어 받는다
  auto e2 = ev.at(2).at(0).value<SseEvent>();
  EXPECT_EQ(e2.event, "event.new");
  EXPECT_EQ(e2.data["type"], "motion");
  EXPECT_EQ(sse.lastEventId(), "8");
}

TEST(Sse, ReconnectsWithLastEventId) {
  FakeHttpServer s;
  ASSERT_TRUE(s.listen());
  s.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
  SseClient sse;
  sse.setBaseUrl(s.url());
  QSignalSpy ev(&sse, &SseClient::event);
  QSignalSpy disc(&sse, &SseClient::disconnected);
  sse.start();
  ASSERT_TRUE(waitFor([&] { return s.sseClientCount() == 1; }));
  s.pushSse("event.new", {{"n", 1}}, "42");
  ASSERT_TRUE(waitFor([&] { return ev.count() == 1; }));

  QElapsedTimer t;
  t.start();
  s.dropSseClients();
  ASSERT_TRUE(waitFor([&] { return disc.count() == 1; }));
  ASSERT_TRUE(waitFor([&] { return s.requests("GET", "/api/v1/events/stream").size() == 2; }, 10000));
  EXPECT_GE(t.elapsed(), 900);  // 첫 재시도는 1초 뒤
  EXPECT_EQ(s.requests("GET", "/api/v1/events/stream").value(1).header("Last-Event-ID"), "42");
  ASSERT_TRUE(waitFor([&] { return s.sseClientCount() == 1; }));
  s.pushSse("event.new", {{"n", 2}}, "43");
  ASSERT_TRUE(waitFor([&] { return ev.count() == 2; }));
  sse.stop();
}

TEST(Sse, MissingEndpointStopsQuietly) {
  FakeHttpServer s;
  ASSERT_TRUE(s.listen());
  SseClient sse;
  sse.setBaseUrl(s.url());
  QSignalSpy disc(&sse, &SseClient::disconnected);
  sse.start();
  ASSERT_TRUE(waitFor([&] { return s.requests().size() == 1; }));
  QTest::qWait(1500);
  EXPECT_EQ(s.requests().size(), 1);  // 404 = SSE 없는 서버 — 다시 시도하지 않는다
  EXPECT_EQ(disc.count(), 0);
}

TEST(Session, ForwardsSseEvents) {
  Cluster c;
  SessionManager sm;
  QSignalSpy ev(&sm, &SessionManager::sseEvent);
  loginTo(sm, {c.a.url().toString()});
  ASSERT_TRUE(waitFor([&] { return c.a.sseClientCount() == 1; }));
  EXPECT_EQ(c.a.requests("GET", "/api/v1/events/stream").value(0).header("Authorization"), "Bearer tok-A-1");
  c.a.pushSse("camera.status", {{"camera", "c1"}}, "1");
  ASSERT_TRUE(waitFor([&] { return ev.count() == 1; }));
  EXPECT_EQ(ev.at(0).at(0).value<SseEvent>().data["camera"], "c1");
}

// ---- media-endpoint ----

TEST(MediaEndpointTest, TicketFromServer) {
  Cluster c;
  c.a.route("GET", "/api/v1/cameras/", [](const FakeHttpServer::Request& r) {
    return Response::json(200, {{"endpoints", json::array({{{"url", "tls://127.0.0.1:7999"},
                                                             {"node_id", "A"},
                                                             {"from_us", r.query.queryItemValue("from").toLongLong()},
                                                             {"to_us", r.query.queryItemValue("to").toLongLong()}}})},
                                {"ticket", "tkt-1"}});
  }, true);
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  std::optional<MediaEndpoint> ep;
  bool done = false;
  sm.fetchMediaEndpoint("cam 1", "playback", 100, 200, [&](std::optional<MediaEndpoint> e, ApiError) {
    ep = e;
    done = true;
  });
  ASSERT_TRUE(waitFor([&] { return done; }));
  ASSERT_TRUE(ep);
  EXPECT_EQ(ep->host, "127.0.0.1");
  EXPECT_EQ(ep->port, 7999);
  EXPECT_EQ(ep->node_id, "A");
  EXPECT_EQ(ep->ticket, "tkt-1");
  EXPECT_EQ(ep->from_us, 100);
  EXPECT_EQ(ep->to_us, 200);
  const auto reqs = c.a.requests("GET", "/api/v1/cameras/cam 1/media-endpoint");
  ASSERT_EQ(reqs.size(), 1);
  const auto& req = reqs[0];
  EXPECT_EQ(req.query.queryItemValue("mode"), "playback");
  EXPECT_EQ(req.header("Authorization"), "Bearer tok-A-1");
}

// 노드를 넘는 재생 계획(PRD R7.5): endpoints[] 를 모두 — 구간마다 노드 · 티켓 · alternates(각자 티켓). 맨 위 ticket 은 옛 클라이언트용.
TEST(MediaEndpointTest, PlaybackPlanKeepsEverySegmentAndAlternates) {
  Cluster c;
  c.a.route("GET", "/api/v1/cameras/", [](const FakeHttpServer::Request&) {
    return Response::json(
        200, {{"endpoints", json::array({{{"url", "tls://127.0.0.1:7101"}, {"node_id", "A"}, {"from_us", 100}, {"to_us", 150},
                                          {"ticket", "tA"},
                                          {"alternates", json::array({{{"url", "tls://127.0.0.1:7103"}, {"node_id", "C"},
                                                                       {"ticket", "tC"}}})}},
                                         {{"url", "tls://127.0.0.1:7102"}, {"node_id", "B"}, {"from_us", 150}, {"to_us", 200},
                                          {"ticket", "tB"}}})},
              {"ticket", "tA"}});
  }, true);
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  std::vector<MediaEndpoint> eps;
  bool done = false;
  sm.fetchPlaybackPlan("cam1", 100, 200, [&](std::vector<MediaEndpoint> e, ApiError) {
    eps = std::move(e);
    done = true;
  });
  ASSERT_TRUE(waitFor([&] { return done; }));
  ASSERT_EQ(eps.size(), 2u);
  EXPECT_EQ(eps[0].port, 7101);
  EXPECT_EQ(eps[0].node_id, "A");
  EXPECT_EQ(eps[0].ticket, "tA");
  EXPECT_EQ(eps[0].from_us, 100);
  EXPECT_EQ(eps[0].to_us, 150);
  ASSERT_EQ(eps[0].alternates.size(), 1u);
  EXPECT_EQ(eps[0].alternates[0].port, 7103);
  EXPECT_EQ(eps[0].alternates[0].node_id, "C");
  EXPECT_EQ(eps[0].alternates[0].ticket, "tC");
  EXPECT_EQ(eps[1].port, 7102);
  EXPECT_EQ(eps[1].node_id, "B");
  EXPECT_EQ(eps[1].ticket, "tB");
  EXPECT_EQ(eps[1].from_us, 150);
  EXPECT_EQ(eps[1].to_us, 200);
  EXPECT_TRUE(eps[1].alternates.empty());
  const auto reqs = c.a.requests("GET", "/api/v1/cameras/cam1/media-endpoint");
  ASSERT_EQ(reqs.size(), 1);
  EXPECT_EQ(reqs[0].query.queryItemValue("from"), "100");
  EXPECT_EQ(reqs[0].query.queryItemValue("to"), "200");
}

TEST(MediaEndpointTest, FallbackWhenServerLacksEndpoint) {
  Cluster c;
  SessionManager sm;
  loginTo(sm, {c.a.url().toString()});
  std::optional<MediaEndpoint> ep;
  bool done = false;
  auto fetch = [&] {
    done = false;
    sm.fetchMediaEndpoint("cam1", "live", 0, 0, [&](std::optional<MediaEndpoint> e, ApiError) {
      ep = e;
      done = true;
    });
    ASSERT_TRUE(waitFor([&] { return done; }));
  };
  fetch();  // 404 → 노드 A 의 media 주소 + token
  ASSERT_TRUE(ep);
  EXPECT_EQ(ep->host, "127.0.0.1");
  EXPECT_EQ(ep->port, 7555);
  EXPECT_TRUE(ep->ticket.isEmpty());
  EXPECT_EQ(ep->token, "tok-A-1");
  EXPECT_EQ(ep->node_id, "A");

  // media 가 빈 노드(B) → REST 호스트:7081
  c.a.close();
  ASSERT_TRUE(waitFor([&] { return sm.state() == State::Online && sm.activeNodeId() == "B"; }, 20000));
  fetch();
  ASSERT_TRUE(ep);
  EXPECT_EQ(ep->host, "127.0.0.1");
  EXPECT_EQ(ep->port, 7081);
  EXPECT_EQ(ep->token, "tok-B-r1");  // B 로는 세션 재개 토큰(U-046 카드 2a), 옛: 재로그인 "tok-B-1"

  // 권한 없음은 대체하지 않고 오류로 끝난다
  c.b.route("GET", "/api/v1/cameras/", [](const auto&) {
    return Response::error(403, "forbidden", QStringLiteral("이 카메라의 live 권한이 없다"));
  }, true);
  ApiError err;
  done = false;
  sm.fetchMediaEndpoint("cam1", "live", 0, 0, [&](std::optional<MediaEndpoint> e, ApiError e2) {
    ep = e;
    err = e2;
    done = true;
  });
  ASSERT_TRUE(waitFor([&] { return done; }));
  EXPECT_FALSE(ep);
  EXPECT_EQ(err.code, "forbidden");
}

// ---- RestLayoutRemote ----

TEST(RestLayoutRemoteTest, OkConflictOfflineAndIfMatch) {
  Cluster c;
  json server_layout = {{"version", 5}, {"tabs", json::array()}};
  c.a.route("GET", "/api/v1/me/layout", [&](const auto&) { return Response::json(200, server_layout); });
  c.a.route("PUT", "/api/v1/me/layout", [&](const FakeHttpServer::Request& r) {
    if (r.header("If-Match") != QByteArray::number(server_layout["version"].get<int64_t>())) {
      auto resp = Response::error(409, "conflict", QStringLiteral("다른 곳에서 먼저 바꿨다"));
      resp.body = QByteArray::fromStdString(
          json{{"error", {{"code", "conflict"}, {"message", "다른 곳에서 먼저 바꿨다"}}}, {"layout", server_layout}}.dump());
      return resp;
    }
    server_layout = r.json();
    server_layout["version"] = server_layout.value("version", 0) + 1;
    return Response::json(200, server_layout);
  });
  SessionManager sm;
  RestLayoutRemote remote(&sm);
  QSignalSpy online(&remote, &ILayoutRemote::onlineChanged);
  EXPECT_FALSE(remote.online());

  std::optional<LayoutRemoteResult> res;
  auto wait = [&] { EXPECT_TRUE(waitFor([&] { return res.has_value(); }, 15000)); };
  remote.fetch([&](LayoutRemoteResult r) { res = r; });
  ASSERT_TRUE(res);  // 로그아웃 상태 — 바로 Offline
  EXPECT_EQ(res->status, LayoutRemoteResult::Status::Offline);

  loginTo(sm, {c.a.url().toString()});
  EXPECT_TRUE(remote.online());
  ASSERT_EQ(online.count(), 1);
  EXPECT_TRUE(online.at(0).at(0).toBool());

  res.reset();
  remote.fetch([&](LayoutRemoteResult r) { res = r; });
  wait();
  EXPECT_EQ(res->status, LayoutRemoteResult::Status::Ok);
  EXPECT_EQ(res->layout["version"], 5);

  res.reset();
  remote.put({{"version", 5}, {"active_tab", "t1"}}, 5, [&](LayoutRemoteResult r) { res = r; });
  wait();
  EXPECT_EQ(res->status, LayoutRemoteResult::Status::Ok);
  EXPECT_EQ(res->layout["version"], 6);
  EXPECT_EQ(res->layout["active_tab"], "t1");
  EXPECT_EQ(c.a.requests("PUT", "/api/v1/me/layout").last().header("If-Match"), "5");

  res.reset();
  remote.put({{"version", 5}, {"active_tab", "t2"}}, 5, [&](LayoutRemoteResult r) { res = r; });
  wait();
  EXPECT_EQ(res->status, LayoutRemoteResult::Status::Conflict);
  EXPECT_EQ(res->layout["version"], 6);
  EXPECT_EQ(res->layout["active_tab"], "t1");
  EXPECT_EQ(res->code, "conflict");

  c.a.route("PUT", "/api/v1/me/layout", [](const auto&) {
    return Response::error(400, "bad_request", QStringLiteral("화면 구성은 JSON 객체여야 한다"));
  });
  res.reset();
  remote.put(json::object(), 6, [&](LayoutRemoteResult r) { res = r; });
  wait();
  EXPECT_EQ(res->status, LayoutRemoteResult::Status::Error);
  EXPECT_EQ(res->message, QStringLiteral("화면 구성은 JSON 객체여야 한다"));

  // 노드가 모두 죽음 → 요청은 Offline, 상태는 Reconnecting 이라 online() 도 false
  c.a.close();
  c.b.close();
  res.reset();
  remote.put(json::object(), 6, [&](LayoutRemoteResult r) { res = r; });
  wait();
  EXPECT_EQ(res->status, LayoutRemoteResult::Status::Offline);
  ASSERT_TRUE(waitFor([&] { return !remote.online(); }, 20000));
  EXPECT_EQ(online.count(), 2);
  res.reset();
  remote.put(json::object(), 6, [&](LayoutRemoteResult r) { res = r; });
  ASSERT_TRUE(res);
  EXPECT_EQ(res->status, LayoutRemoteResult::Status::Offline);
}
