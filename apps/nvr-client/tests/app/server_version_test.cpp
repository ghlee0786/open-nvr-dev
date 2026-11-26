// R21.3 · E2E-S0-06 「서버 제품 버전을 다르게 → 버전 불일치 경고」 — 로그인 뒤 GET /system/version 을 이 클라이언트 판과 대조한다.
#include <QStatusBar>
#include <QTest>
#include <gtest/gtest.h>
#include <nvr_buildinfo.h>

#include "app/app_controller.h"
#include "common/json_util.h"
#include "net/session_manager.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/main_window.h"

using namespace nvr::client;
using nlohmann::json;
using test::FakeHttpServer;
using test::waitFor;
using Response = FakeHttpServer::Response;

namespace {

struct ServerVersion : ::testing::Test {
  FakeHttpServer http;
  std::string version = NVR_PRODUCT_VERSION;

  void SetUp() override {
    test::tempDataDir();
    ASSERT_TRUE(http.listen());
    http.route("POST", "/api/v1/auth/login", [this](const auto&) {
      return Response::json(200, {{"token", "tok"},
                                  {"user", {{"id", "u1"}, {"username", "admin"}}},
                                  {"permissions", json::array()},
                                  {"cluster", {{"nodes", json::array({{{"id", "A"}, {"url", ss(http.url().toString())},
                                                                       {"media", ""}, {"role", "active"}}})}}}});
    });
    http.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
    http.route("GET", "/api/v1/cameras", [](const auto&) { return Response::json(200, json::array()); });
    http.route("GET", "/api/v1/me/layout", [](const auto&) { return Response::json(200, {{"version", 1}}); });
    http.route("GET", "/api/v1/system/version",
               [this](const auto&) { return Response::json(200, {{"product", NVR_PRODUCT_NAME}, {"version", version}}); });
  }

  QString notice(app::AppController& app) const { return app.window()->statusBar()->currentMessage(); }
};

}  // namespace

TEST_F(ServerVersion, DifferentServerVersionWarns) {
  version = "0.0.1-other";
  app::AppController app(app::AppController::Options{});
  app.start({http.url().toString()}, QStringLiteral("admin"), QStringLiteral("pw"));
  ASSERT_TRUE(waitFor([&] { return app.session()->state() == net::SessionManager::State::Online; }, 30000));
  EXPECT_TRUE(waitFor([&] { return notice(app).contains(QStringLiteral("서버 제품 버전 0.0.1-other")); }, 10000))
      << notice(app).toStdString();
  EXPECT_TRUE(notice(app).contains(QStringLiteral(NVR_PRODUCT_VERSION)));
}

TEST_F(ServerVersion, SameVersionStaysQuiet) {
  app::AppController app(app::AppController::Options{});
  app.start({http.url().toString()}, QStringLiteral("admin"), QStringLiteral("pw"));
  ASSERT_TRUE(waitFor([&] { return app.session()->state() == net::SessionManager::State::Online; }, 30000));
  ASSERT_TRUE(waitFor([&] { return !http.requests("GET", QStringLiteral("/api/v1/system/version")).isEmpty(); }, 10000));
  QTest::qWait(500);
  EXPECT_FALSE(notice(app).contains(QStringLiteral("서버 제품 버전"))) << notice(app).toStdString();
}
