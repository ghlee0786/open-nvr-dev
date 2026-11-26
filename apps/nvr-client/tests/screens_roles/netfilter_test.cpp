// V6 · PRD R8.7 접속 허용 · 차단 목록 — CIDR 입력 검사 · 막힘 판정 · 화면(읽기 · 더하기 · 지우기 · 저장 · 이 PC 를 막는 저장의 확인 ·
// 서버 409 self_lockout) · 설치(system.config 가 있을 때만 설정 목록에).
#include <QAbstractButton>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/roles/netfilter_page.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/main_window.h"

using namespace nvr::client;
using namespace nvr::client::screens::roles;
using nlohmann::json;
using test::FakeHttpServer;
using test::waitUntil;
using Response = FakeHttpServer::Response;

namespace {
constexpr int kWait = 10000;
}

TEST(NetfilterLogic, NormalizeCidr) {
  EXPECT_EQ(normalizeCidr(QStringLiteral("10.0.0.5")), QStringLiteral("10.0.0.5/32"));
  EXPECT_EQ(normalizeCidr(QStringLiteral(" 10.0.0.7/24 ")), QStringLiteral("10.0.0.0/24"));  // 호스트 비트 0
  EXPECT_EQ(normalizeCidr(QStringLiteral("2001:db8::1")), QStringLiteral("2001:db8::1/128"));
  EXPECT_EQ(normalizeCidr(QStringLiteral("2001:db8::5/32")), QStringLiteral("2001:db8::/32"));
  // 줄여 쓴 IPv4 · 정수 · 8진처럼 보이는 앞자리 0 도 거절(리뷰2 a0fc M1)
  for (const char* bad : {"", "abc", "300.1.1.1", "10.0.0.0/33", "2001:db8::/129", "10.0.0.0/-1", "10.0.0.0/", "10.0", "10.1.2",
                          "127.1", "167772161", "010.1.1.1", "10.0.0.0/024x"})
    EXPECT_FALSE(normalizeCidr(QString::fromLatin1(bad)).has_value()) << bad;
}

TEST(NetfilterLogic, Blocks) {
  const QList<NetfilterEntry> list{{QStringLiteral("10.0.0.0/24"), QStringLiteral("관제실")},
                                   {QStringLiteral("2001:db8::/32"), QString()}};
  const QHostAddress in(QStringLiteral("10.0.0.5")), out(QStringLiteral("10.0.1.5")), v6(QStringLiteral("2001:db8::9"));
  EXPECT_FALSE(netfilterBlocks(QStringLiteral("allow"), list, in));
  EXPECT_TRUE(netfilterBlocks(QStringLiteral("allow"), list, out));
  EXPECT_FALSE(netfilterBlocks(QStringLiteral("allow"), list, v6));
  EXPECT_TRUE(netfilterBlocks(QStringLiteral("deny"), list, in));
  EXPECT_FALSE(netfilterBlocks(QStringLiteral("deny"), list, out));
  EXPECT_FALSE(netfilterBlocks(QStringLiteral("off"), list, out));
  EXPECT_TRUE(netfilterBlocks(QStringLiteral("allow"), {}, in));  // 빈 허용 목록 = 모두 막음
}

namespace {

struct NetfilterPageTest : ::testing::Test {
  FakeHttpServer http;
  net::RestClient rest;
  json current = {{"mode", "allow"}, {"entries", json::array({{{"cidr", "10.0.0.0/24"}, {"label", "관제실"}}})}};
  int put_status = 200;
  QStringList asked;
  bool answer = true;
  QList<QHostAddress> local{QHostAddress(QStringLiteral("10.0.0.5"))};

  void SetUp() override {
    ASSERT_TRUE(http.listen());
    http.route("GET", QStringLiteral("/api/v1/system/netfilter"), [this](const auto&) { return Response::json(200, current); });
    http.route("PUT", QStringLiteral("/api/v1/system/netfilter"), [this](const FakeHttpServer::Request& req) {
      if (put_status != 200)
        return Response::error(put_status, QStringLiteral("self_lockout"), QStringLiteral("요청한 단말 자신을 막는 목록은 저장하지 않는다"));
      current = req.json();
      return Response::json(200, current);
    });
    rest.setBaseUrl(http.url());
  }

  NetfilterPage::Deps deps() {
    NetfilterPage::Deps d;
    d.rest = &rest;
    d.local_addresses = [this] { return local; };
    d.confirm = [this](const QString& text) {
      asked << text;
      return answer;
    };
    return d;
  }

  template <class T>
  static T* child(QWidget* w, const char* name) {
    return w->findChild<T*>(QString::fromLatin1(name));
  }
};

}  // namespace

TEST_F(NetfilterPageTest, LoadAddRemoveSaveAndSelfLockout) {
  NetfilterPage p(deps());
  p.show();
  p.reload();
  auto* table = child<QTableWidget>(&p, "NF-table");
  ASSERT_NE(table, nullptr);
  ASSERT_TRUE(waitUntil([&] { return table->rowCount() == 1; }, kWait));
  EXPECT_TRUE(child<QAbstractButton>(&p, "NF-mode-allow")->isChecked());
  EXPECT_EQ(table->item(0, 0)->text(), QStringLiteral("10.0.0.0/24"));
  EXPECT_EQ(table->item(0, 1)->text(), QStringLiteral("관제실"));

  // 입력 검사 — 틀리면 [더하기] 를 끄고 까닭을 보인다
  auto* cidr = child<QLineEdit>(&p, "NF-cidr");
  auto* add = child<QPushButton>(&p, "NF-add");
  cidr->setText(QStringLiteral("300.1.1.1"));
  EXPECT_FALSE(add->isEnabled());
  EXPECT_FALSE(child<QLabel>(&p, "NF-error")->isHidden());
  cidr->setText(QStringLiteral("192.168.1.9"));
  child<QLineEdit>(&p, "NF-label")->setText(QStringLiteral("점검 PC"));
  ASSERT_TRUE(add->isEnabled());
  EXPECT_TRUE(child<QLabel>(&p, "NF-error")->isHidden());
  add->click();
  ASSERT_EQ(table->rowCount(), 2);
  EXPECT_EQ(table->item(1, 0)->text(), QStringLiteral("192.168.1.9/32"));
  EXPECT_TRUE(cidr->text().isEmpty());

  // 이 PC(10.0.0.5)는 허용 목록 안 — 묻지 않고 저장
  child<QPushButton>(&p, "NF-save")->click();
  ASSERT_TRUE(waitUntil([&] { return http.requests("PUT", QStringLiteral("/api/v1/system/netfilter")).size() == 1; }, kWait));
  EXPECT_TRUE(asked.isEmpty());
  const json body = http.requests("PUT", QStringLiteral("/api/v1/system/netfilter")).back().json();
  EXPECT_EQ(body["mode"], "allow");
  ASSERT_EQ(body["entries"].size(), 2u);
  EXPECT_EQ(body["entries"][1]["cidr"], "192.168.1.9/32");
  EXPECT_EQ(body["entries"][1]["label"], "점검 PC");
  ASSERT_TRUE(waitUntil([&] { return child<QLabel>(&p, "NF-status")->text().contains(QStringLiteral("저장했습니다")); }, kWait));

  // 차단(deny)으로 바꾸면 이 PC 가 막힌다 — 먼저 묻고, 아니라면 보내지 않는다
  child<QAbstractButton>(&p, "NF-mode-deny")->click();
  answer = false;
  child<QPushButton>(&p, "NF-save")->click();
  ASSERT_EQ(asked.size(), 1);
  EXPECT_TRUE(asked[0].contains(QStringLiteral("10.0.0.5"))) << asked[0].toStdString();
  EXPECT_EQ(http.requests("PUT", QStringLiteral("/api/v1/system/netfilter")).size(), 1);

  // 그래도 저장 — 서버가 요청한 단말 자신을 막는다고 거절(409 self_lockout)하면 그 까닭을 보인다
  answer = true;
  put_status = 409;
  child<QPushButton>(&p, "NF-save")->click();
  EXPECT_EQ(asked.size(), 2);
  ASSERT_TRUE(waitUntil([&] { return child<QLabel>(&p, "NF-status")->text().contains(QStringLiteral("자신을 막는")); }, kWait));
  EXPECT_EQ(http.requests("PUT", QStringLiteral("/api/v1/system/netfilter")).size(), 2);

  // 지우기 — 고른 줄
  table->selectRow(0);
  child<QPushButton>(&p, "NF-remove")->click();
  ASSERT_EQ(table->rowCount(), 1);
  EXPECT_EQ(table->item(0, 0)->text(), QStringLiteral("192.168.1.9/32"));
}

// 설치: system.config 가 있는 사용자만 설정 목록 「접속 허용 · 차단」이 생기고, 로그아웃하면 빠진다(서버 403 에 기대지 않는다)
TEST(NetfilterInstall, OnlyWithSystemConfig) {
  test::tempDataDir();
  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  json permissions = json::array({"live.view"});
  http.route("POST", QStringLiteral("/api/v1/auth/login"), [&](const FakeHttpServer::Request&) {
    return Response::json(200, {{"token", "tok"},
                                {"user", {{"id", "u1"}, {"username", "kim"}}},
                                {"permissions", permissions},
                                {"cluster", {{"nodes", json::array({{{"id", "A"},
                                                                     {"url", http.url().toString().toStdString()},
                                                                     {"media", "tls://127.0.0.1:1"},
                                                                     {"role", "active"}}})}}}});
  });
  http.route("GET", QStringLiteral("/api/v1/events/stream"), [](const FakeHttpServer::Request&) { return Response::sseStream(); });
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installRoles(ctx);
  const auto login = [&] {
    session.login({http.url().toString()}, QStringLiteral("kim"), QStringLiteral("pw"));
    return waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, kWait);
  };
  ASSERT_TRUE(login());
  EXPECT_FALSE(window.settingsPageIds().contains(QStringLiteral("netfilter")));
  session.logout();
  permissions = json::array({"system.config"});
  ASSERT_TRUE(login());
  ASSERT_TRUE(waitUntil([&] { return window.settingsPageIds().contains(QStringLiteral("netfilter")); }, kWait));
  session.logout();
  EXPECT_FALSE(window.settingsPageIds().contains(QStringLiteral("netfilter")));
}
