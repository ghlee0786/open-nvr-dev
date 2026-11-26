// V7a · PRD R21.8 설정 백업 — 비밀번호 두 번 · 받은 파일을 고른 곳에만(취소면 쓰지 않음) · 보낸 뒤 비밀번호 지움 · 서버 오류 까닭 ·
// 설치(system.config 일 때만 설정 목록, 로그아웃하면 빠짐).
#include <QCoreApplication>
#include <QFile>
#include <QLabel>
#include <QPointer>
#include <QTest>
#include <QLineEdit>
#include <QPushButton>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "screens/storage_cluster/config_backup_page.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/main_window.h"

using namespace nvr::client;
using nvr::client::screens::storage_cluster::ConfigBackupPage;
using nlohmann::json;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using Response = FakeHttpServer::Response;

namespace {

const QByteArray kFile("NCB\x00\x01 config", 13);
const char* const kName = "nvr-config-A-20261126T000000Z.ncb";

struct ConfigBackupTest : ::testing::Test {
  FakeHttpServer http;
  net::RestClient rest;
  int status = 200;
  QString suggested, save_to;

  void SetUp() override {
    save_to = test::tempDataDir() + QStringLiteral("/backup.ncb");
    QFile::remove(save_to);
    ASSERT_TRUE(http.listen());
    http.route("POST", QStringLiteral("/api/v1/system/config-backup"), [this](const FakeHttpServer::Request&) {
      if (status != 200) return Response::error(status, QStringLiteral("weak_password"), QStringLiteral("비밀번호가 규칙에 맞지 않는다"));
      Response r;
      r.headers = {{"Content-Type", "application/octet-stream"},
                   {"Content-Disposition", QByteArray("attachment; filename=\"") + kName + "\""}};
      r.body = kFile;
      return r;
    });
    rest.setBaseUrl(http.url());
  }

  ConfigBackupPage::Deps deps() {
    ConfigBackupPage::Deps d;
    d.rest = &rest;
    d.save_path = [this](const QString& s) {
      suggested = s;
      return save_to;
    };
    return d;
  }

  template <class T>
  static T* child(QWidget* w, const char* name) {
    return w->findChild<T*>(QString::fromLatin1(name));
  }
};

}  // namespace

TEST_F(ConfigBackupTest, BackupWritesChosenFileOnly) {
  ConfigBackupPage p(deps());
  auto* pw = child<QLineEdit>(&p, "CB-password");
  auto* pw2 = child<QLineEdit>(&p, "CB-password2");
  auto* go = child<QPushButton>(&p, "CB-backup");
  ASSERT_TRUE(pw && pw2 && go);
  EXPECT_EQ(pw->echoMode(), QLineEdit::Password);
  EXPECT_FALSE(go->isEnabled());  // 비밀번호가 없다
  pw->setText(QStringLiteral("Backup#Pass12"));
  pw2->setText(QStringLiteral("Backup#Pass13"));
  EXPECT_FALSE(go->isEnabled());  // 두 번이 다르다
  pw2->setText(QStringLiteral("Backup#Pass12"));
  ASSERT_TRUE(go->isEnabled());
  go->click();
  ASSERT_TRUE(waitFor([&] { return QFile::exists(save_to); }));
  EXPECT_EQ(http.requests("POST", QStringLiteral("/api/v1/system/config-backup")).back().json()["password"], "Backup#Pass12");
  EXPECT_TRUE(pw->text().isEmpty());  // 보낸 뒤 입력란에서 지운다
  EXPECT_TRUE(pw2->text().isEmpty());
  EXPECT_EQ(suggested, QString::fromLatin1(kName));
  QFile f(save_to);
  ASSERT_TRUE(f.open(QIODevice::ReadOnly));
  EXPECT_EQ(f.readAll(), kFile);
  f.close();
  EXPECT_TRUE(child<QLabel>(&p, "CB-status")->text().contains(QStringLiteral("저장했습니다")));

  // 저장할 곳을 고르지 않으면(취소) 아무 파일도 쓰지 않는다
  QFile::remove(save_to);
  save_to.clear();
  pw->setText(QStringLiteral("Backup#Pass12"));
  pw2->setText(QStringLiteral("Backup#Pass12"));
  go->click();
  ASSERT_TRUE(waitFor([&] { return http.requests("POST", QStringLiteral("/api/v1/system/config-backup")).size() == 2; }));
  ASSERT_TRUE(waitFor([&] { return child<QLabel>(&p, "CB-status")->text().contains(QStringLiteral("취소")); }));

  // 서버가 거절(400 weak_password) — 까닭을 보이고 파일을 묻지 않는다
  status = 400;
  suggested.clear();
  pw->setText(QStringLiteral("short"));
  pw2->setText(QStringLiteral("short"));
  go->click();
  ASSERT_TRUE(waitFor([&] { return child<QLabel>(&p, "CB-status")->text().contains(QStringLiteral("규칙에 맞지 않는다")); }));
  EXPECT_TRUE(suggested.isEmpty());
  EXPECT_EQ(child<QLabel>(&p, "CB-status")->textFormat(), Qt::PlainText);
}

// 리뷰 4cf9 MINOR ①: 저장 대화 상자가 떠 있는 동안 로그아웃으로 페이지가 지워져도(설정 목록에서 빠짐 · deleteLater)
// 대화 상자에서 돌아온 뒤 충돌하지 않고 파일도 쓰지 않는다
TEST_F(ConfigBackupTest, PageDeletedDuringSaveDialogWritesNothing) {
  QPointer<ConfigBackupPage> guard;
  ConfigBackupPage::Deps d = deps();
  d.save_path = [&](const QString&) {
    guard->deleteLater();  // 대화 상자 안에서 로그아웃 → removeSettingsPage 를 흉내
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return save_to;
  };
  auto* page = new ConfigBackupPage(std::move(d));
  guard = page;
  child<QLineEdit>(page, "CB-password")->setText(QStringLiteral("Backup#Pass12"));
  child<QLineEdit>(page, "CB-password2")->setText(QStringLiteral("Backup#Pass12"));
  child<QPushButton>(page, "CB-backup")->click();
  ASSERT_TRUE(waitFor([&] { return guard.isNull(); }));
  QTest::qWait(100);
  EXPECT_FALSE(QFile::exists(save_to));
}

// 설치: system.config 가 있는 사용자만 설정 목록 「설정 백업」이 생기고, 로그아웃하면 빠진다(V6 · V8 와 같은 함정)
TEST(ConfigBackupInstall, OnlyWithSystemConfig) {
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
  screens::installStorageCluster(ctx);
  const auto login = [&] {
    session.login({http.url().toString()}, QStringLiteral("kim"), QStringLiteral("pw"));
    return waitFor([&] { return session.state() == net::SessionManager::State::Online; });
  };
  ASSERT_TRUE(login());
  EXPECT_FALSE(window.settingsPageIds().contains(QStringLiteral("config_backup")));
  session.logout();
  permissions = json::array({"system.config"});
  ASSERT_TRUE(login());
  ASSERT_TRUE(waitFor([&] { return window.settingsPageIds().contains(QStringLiteral("config_backup")); }));
  session.logout();
  EXPECT_FALSE(window.settingsPageIds().contains(QStringLiteral("config_backup")));
}
