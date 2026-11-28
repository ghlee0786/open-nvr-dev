// 로그인 실패 처리(app/login_flow.h) — 지문 확인 창 · 로그인 창이 뜨는 때와 어느 계정으로 다시 로그인하는가.
// 가짜 서버는 TLS 다. 전역 지문을 지우면(reset) 아직 붙지 않은 서버는 "처음 보는 인증서" 가 된다.
#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include "app/login_flow.h"
#include "net/tls_trust.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using app::LoginFlow;
using net::SessionManager;
using test::FakeHttpServer;
using test::waitUntil;
using Response = FakeHttpServer::Response;

namespace {

constexpr int kWaitMs = 15000;
const QString kWrongFingerprint = QString(QStringLiteral("00:")).repeated(31) + QStringLiteral("00");

struct LoginFlowTest : ::testing::Test {
  FakeHttpServer server, other;  // other = 이중화의 다른 노드 · 다른 서버(아직 붙지 않았다)
  bool announce = false;         // 로그인 응답이 other 를 Active 노드로 알린다
  SessionManager session;
  int confirms = 0, asks = 0, quits = 0;
  bool locked = false, trust = true;
  LoginFlow::Input prefill;
  QString ask_error;
  std::optional<LoginFlow::Input> answer;
  LoginFlow flow{&session,
                 {[this](const LoginFlow::Input& in) { session.login(in.servers, in.user, in.password); },
                  [this](const LoginFlow::Input& in, const QString& error) {
                    ++asks;
                    prefill = in;
                    ask_error = error;
                    return answer;
                  },
                  [this](const QString&, const QString&) {
                    ++confirms;
                    return trust;
                  },
                  [this] { ++quits; }, [this] { return locked; }}};

  void SetUp() override {
    test::tempDataDir();
    for (FakeHttpServer* f : {&server, &other}) {
      ASSERT_TRUE(f->listen());
      f->route("POST", "/api/v1/auth/login", [this](const FakeHttpServer::Request& r) {
        nlohmann::json nodes = nlohmann::json::array();
        if (announce) nodes.push_back({{"id", "B"}, {"url", other.url().toString().toStdString()}, {"role", "active"}});
        // resume_secret — 장애 조치는 세션 재개로(U-046 카드 2a). 신뢰 실패 시험은 재개 요청이 서버에 닿기 전에 멈춘다
        return Response::json(200, {{"token", "tok"}, {"resume_secret", "sec"}, {"user", {{"id", "u1"}, {"username", r.json().value("user", "")}}},
                                    {"cluster", {{"nodes", nodes}}}});
      });
      f->route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
    }
    net::TlsTrust::instance().reset();  // 처음 보는 인증서
  }
  void TearDown() override { net::TlsTrust::instance().reset(); }
  QString url() const { return server.url().toString(); }
  // 로그인한 서버의 인증서가 바뀌었다(고정 지문 불일치) — other 는 처음 보는 인증서 그대로다. 모든 노드가 신뢰 실패가 된다.
  void breakTrust() {
    server.close();  // 열린 연결(keep-alive)을 끊어 핸드셰이크부터 다시 하게 한다
    ASSERT_TRUE(server.restart());
    net::TlsTrust::instance().reset();  // restart 가 고정한 전역 지문을 지운다
    net::TlsTrust::instance().trust(hostPort(), kWrongFingerprint);
  }
  QString hostPort() const { return net::TlsTrust::hostPort(QStringLiteral("127.0.0.1"), server.port()); }
  // 로그인 요청의 "사용자/비밀번호"
  QStringList sent() const { return sentTo(server) + sentTo(other); }
  static QStringList sentTo(const FakeHttpServer& f) {
    QStringList out;
    for (const auto& r : f.requests("POST", QStringLiteral("/api/v1/auth/login")))
      out << QString::fromStdString(r.json().value("user", "") + "/" + r.json().value("password", ""));
    return out;
  }
  bool online() { return waitUntil([&] { return session.state() == SessionManager::State::Online; }, kWaitMs); }
};

}  // namespace

// 사용자가 누른 로그인이 처음 보는 인증서에서 멈추면 지문을 확인받고 같은 입력으로 이어 간다
TEST_F(LoginFlowTest, ConfirmsFirstSeenCertificateOfOwnLogin) {
  flow.start({{url()}, QStringLiteral("kim"), QStringLiteral("pw-kim")});
  ASSERT_TRUE(online());
  EXPECT_EQ(confirms, 1);
  EXPECT_EQ(asks, 0);
  EXPECT_EQ(sent(), QStringList{QStringLiteral("kim/pw-kim")});
}

// 다른 곳(잠금 화면의 [다른 계정으로 로그인])이 시작한 로그인 — 처음 계정의 비밀번호로 로그인하지 않고 지금 계정으로 다시 받는다
TEST_F(LoginFlowTest, UsesCurrentAccountNotTheFirstOne) {
  flow.start({{url()}, QStringLiteral("kim"), QStringLiteral("pw-kim")});
  ASSERT_TRUE(online());
  session.logout();
  server.clearRequests();
  const QString second = other.url().toString();
  answer = LoginFlow::Input{{second}, QStringLiteral("lee"), QStringLiteral("pw-lee2")};
  session.login({second}, QStringLiteral("lee"), QStringLiteral("pw-lee"));
  ASSERT_TRUE(waitUntil([&] { return confirms == 2 && (asks == 1 || !sent().isEmpty()); }, kWaitMs));
  EXPECT_EQ(asks, 1);
  EXPECT_EQ(prefill.user, QStringLiteral("lee"));
  EXPECT_EQ(prefill.servers, QStringList{second});
  EXPECT_TRUE(prefill.password.isEmpty());
  ASSERT_TRUE(online());
  EXPECT_EQ(sent(), QStringList{QStringLiteral("lee/pw-lee2")});
}

// 장애 조치가 신뢰 실패로 멈추면 지문 창 없이 로그인 창 한 번(비밀번호를 다시 받는다)
TEST_F(LoginFlowTest, FailoverFailureNeverOffersTrust) {
  announce = true;
  flow.start({{url()}, QStringLiteral("kim"), QStringLiteral("pw-kim")});
  ASSERT_TRUE(online());
  session.login({url()}, QStringLiteral("lee"), QStringLiteral("pw-lee"));
  ASSERT_TRUE(waitUntil([&] { return sent().size() == 2 && session.state() == SessionManager::State::Online; }, kWaitMs));
  confirms = 0;
  breakTrust();
  session.reportConnectionLost(QStringLiteral("시험"));
  ASSERT_TRUE(waitUntil([&] { return asks >= 1 || confirms >= 1; }, kWaitMs));
  QTest::qWait(1500);
  EXPECT_EQ(confirms, 0);
  EXPECT_EQ(asks, 1);
  EXPECT_EQ(prefill.user, QStringLiteral("lee"));
  EXPECT_TRUE(prefill.password.isEmpty());
  EXPECT_FALSE(ask_error.isEmpty());
  EXPECT_EQ(quits, 1);  // 취소
  EXPECT_EQ(sent().size(), 2);
}

// spare 26: 주 창 [로그아웃] 뒤 로그인 창을 다시 띄운다(전에는 「로그아웃됨」 막다른 길) — 다른 사용자로 로그인하면 이어 간다.
// 주소는 채우고 비밀번호는 비운다
TEST_F(LoginFlowTest, LogoutAsksForLoginAndSignsInOtherUser) {
  flow.start({{url()}, QStringLiteral("kim"), QStringLiteral("pw-kim")});
  ASSERT_TRUE(online());
  answer = LoginFlow::Input{{url()}, QStringLiteral("lee"), QStringLiteral("pw-lee")};
  session.logout();
  ASSERT_TRUE(waitUntil([&] { return asks == 1; }, kWaitMs));
  EXPECT_EQ(prefill.servers, QStringList{url()});
  EXPECT_TRUE(prefill.password.isEmpty());
  EXPECT_TRUE(ask_error.isEmpty()) << ask_error.toStdString();
  ASSERT_TRUE(online());
  EXPECT_EQ(sent().last(), QStringLiteral("lee/pw-lee"));
  EXPECT_EQ(quits, 0);
}

// spare 26: 로그아웃 뒤 로그인 창을 닫으면(취소) 끝낸다 — 로그인 실패 뒤 취소와 같다
TEST_F(LoginFlowTest, LogoutThenCancelQuits) {
  flow.start({{url()}, QStringLiteral("kim"), QStringLiteral("pw-kim")});
  ASSERT_TRUE(online());
  session.logout();
  ASSERT_TRUE(waitUntil([&] { return quits == 1; }, kWaitMs));
  EXPECT_EQ(asks, 1);
}

// spare 26: 잠금 화면의 [다른 계정으로 로그인] 은 자기 로그인 창을 띄운다 — 잠긴 동안의 로그아웃에는 창을 하나 더 띄우지 않는다
TEST_F(LoginFlowTest, LogoutWhileLockedLeavesLoginToLockScreen) {
  flow.start({{url()}, QStringLiteral("kim"), QStringLiteral("pw-kim")});
  ASSERT_TRUE(online());
  locked = true;
  session.logout();
  QTest::qWait(500);
  EXPECT_EQ(asks, 0);
  EXPECT_EQ(quits, 0);
}

// 잠긴 동안에는 창을 띄우지 않는다 — 덮개가 입력을 막아 조작할 수 없다. 저장한 비밀번호로 다시 로그인하지도 않는다.
TEST_F(LoginFlowTest, NoDialogWhileLocked) {
  announce = true;
  flow.start({{url()}, QStringLiteral("kim"), QStringLiteral("pw-kim")});
  ASSERT_TRUE(online());
  confirms = 0;
  locked = true;
  breakTrust();
  session.reportConnectionLost(QStringLiteral("시험"));
  ASSERT_TRUE(waitUntil([&] { return session.state() == SessionManager::State::LoggedOut || confirms + asks > 0; }, kWaitMs));
  QTest::qWait(500);
  EXPECT_EQ(confirms, 0);
  EXPECT_EQ(asks, 0);
  EXPECT_EQ(quits, 0);
  EXPECT_EQ(sent().size(), 1);
}
