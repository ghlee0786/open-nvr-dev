// S0-01 재시도 타이머 — 모든 노드에 연결할 수 없어 실패한 로그인은 다시 묻는 대화 상자에 같은 비밀번호를 남긴다(메모리의 칸만,
// 화면의 타이머가 그 입력으로 다시 로그인). 서버가 답한 실패(비밀번호 틀림 등)는 비밀번호를 비운다.
#include <gtest/gtest.h>

#include "app/login_flow.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using app::LoginFlow;
using test::FakeHttpServer;
using test::waitUntil;
using Response = FakeHttpServer::Response;

namespace {

struct LoginRetryFlow : ::testing::Test {
  FakeHttpServer server;
  net::SessionManager session;
  int asks = 0;
  LoginFlow::Input prefill;
  LoginFlow flow{&session,
                 {[this](const LoginFlow::Input& in) { session.login(in.servers, in.user, in.password); },
                  [this](const LoginFlow::Input& in, const QString&) {
                    ++asks;
                    prefill = in;
                    return std::optional<LoginFlow::Input>{};
                  },
                  [](const QString&, const QString&) { return true; }, [] {}, [] { return false; }}};

  void SetUp() override {
    test::tempDataDir();
    ASSERT_TRUE(server.listen());
    server.route("POST", "/api/v1/auth/login",
                 [](const auto&) { return Response::error(401, "invalid_credentials", QStringLiteral("틀렸다")); });
  }
};

}  // namespace

TEST_F(LoginRetryFlow, UnreachableKeepsPasswordForRetry) {
  const QString url = server.url().toString();
  server.close();  // 아무도 듣지 않는다 — 연결 불가
  flow.start({{url}, QStringLiteral("kim"), QStringLiteral("pw-kim")});
  ASSERT_TRUE(waitUntil([&] { return asks == 1; }, 30000));
  EXPECT_EQ(prefill.user, QStringLiteral("kim"));
  EXPECT_EQ(prefill.password, QStringLiteral("pw-kim"));
}

TEST_F(LoginRetryFlow, ServerAnsweredFailureClearsPassword) {
  flow.start({{server.url().toString()}, QStringLiteral("kim"), QStringLiteral("pw-kim")});
  ASSERT_TRUE(waitUntil([&] { return asks == 1; }, 30000));
  EXPECT_TRUE(prefill.password.isEmpty());
}

// V2: 서버가 인증 실패로 답한 경우(401 login_failed · 423 account_locked)는 다시 묻는 대화 상자의 비밀번호 칸이 빈다.
// 서버 응답이 없는 연결 불가만 재시도를 위해 남긴다(위 UnreachableKeepsPasswordForRetry — 83e1 그대로).
TEST_F(LoginRetryFlow, LoginFailedAndLockedClearPassword) {
  server.route("POST", "/api/v1/auth/login", [](const auto&) {
    return Response::error(401, "login_failed", QStringLiteral("로그인할 수 없다. 입력을 확인하거나 관리자에게 문의한다"));
  });
  flow.start({{server.url().toString()}, QStringLiteral("kim"), QStringLiteral("pw-kim")});
  ASSERT_TRUE(waitUntil([&] { return asks == 1; }, 30000));
  EXPECT_EQ(prefill.user, QStringLiteral("kim"));
  EXPECT_TRUE(prefill.password.isEmpty());

  server.route("POST", "/api/v1/auth/login",
               [](const auto&) { return Response::error(423, "account_locked", QStringLiteral("잠겼다")); });
  flow.start({{server.url().toString()}, QStringLiteral("kim"), QStringLiteral("pw-kim")});
  ASSERT_TRUE(waitUntil([&] { return asks == 2; }, 30000));
  EXPECT_TRUE(prefill.password.isEmpty());
}
