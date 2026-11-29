// V7a · PRD R21.8 설정 백업 — 비밀번호 두 번 · 받은 파일을 고른 곳에만(취소면 쓰지 않음) · 보낸 뒤 비밀번호 지움 · 서버 오류 까닭 ·
// 설치(system.config 일 때만 설정 목록, 로그아웃하면 빠짐).
#include <QCoreApplication>
#include <QFile>
#include <QLabel>
#include <QPointer>
#include <QTest>
#include <QLineEdit>
#include <QPushButton>
#include <QComboBox>
#include <QTemporaryDir>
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

// V7b · PRD R21.8: 설정 복원 — 파일 고르기 → [미리 보기](dry_run) 로 바뀔 계정 · 프로파일 · 비밀번호 초기화 요약 → [복원] 은 미리 본
// 같은 조건일 때만 켜지고, 되돌릴 수 없으므로 한 번 더 묻는다 → 결과 요약. 비밀번호는 보낸 뒤 입력란에서 지운다.
TEST_F(ConfigBackupTest, RestorePreviewConfirmApply) {
  QTemporaryDir dir;
  const QString file = dir.filePath(QStringLiteral("nvr-config-A.ncb"));
  {
    QFile f(file);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write(QByteArray("NCB-RESTORE-BYTES"));
  }
  QList<QByteArray> bodies;
  int status = 200;
  json error_body;
  http.route("POST", QStringLiteral("/api/v1/system/config-restore"), [&](const FakeHttpServer::Request& req) {
    bodies << req.body;
    if (status != 200) {
      Response r = Response::json(status, error_body);
      return r;
    }
    const bool dry = req.body.contains(QByteArray("name=\"dry_run\"\r\n\r\ntrue"));
    json out = {{"ok", true},
                {"mode", "replace"},
                {"counts", {{"users", {{"upserted", 2}, {"removed", 1}}}, {"roles", {{"upserted", 1}, {"removed", 0}}}}},
                {"changes", {{"users", json::array({{{"id", "u2"}, {"username", "lee.op"}, {"change", "removed"}},
                                                    {{"id", "u3"}, {"username", "kim.op"}, {"change", "updated"}}})},
                             {"roles", json::array({{{"id", "r1"}, {"name", "야간 관제"}, {"change", "added"}}})}}},
                {"password_reset", json::array({"u3"})},
                {"config_local_kept", json::array()}};
    if (dry) out["dry_run"] = true;
    return Response::json(200, out);
  });
  QStringList asked;
  bool answer = true;
  ConfigBackupPage::Deps d = deps();
  d.open_path = [&] { return file; };
  d.confirm = [&](const QString& text) {
    asked << text;
    return answer;
  };
  ConfigBackupPage p(std::move(d));
  auto* apply = child<QPushButton>(&p, "CB-restore-apply");
  auto* preview = child<QPushButton>(&p, "CB-restore-preview");
  ASSERT_TRUE(apply && preview);
  EXPECT_FALSE(apply->isEnabled());  // 미리 보기 전에는 복원할 수 없다
  child<QPushButton>(&p, "CB-restore-file")->click();
  EXPECT_TRUE(child<QLabel>(&p, "CB-restore-name")->text().contains(QStringLiteral("nvr-config-A.ncb")));
  child<QLineEdit>(&p, "CB-restore-password")->setText(QStringLiteral("Backup#Pass12"));
  child<QLineEdit>(&p, "CB-restore-current")->setText(QStringLiteral("Admin#Pass12"));
  auto* mode = child<QComboBox>(&p, "CB-restore-mode");
  mode->setCurrentIndex(mode->findData(QStringLiteral("replace")));
  ASSERT_TRUE(preview->isEnabled());
  preview->click();
  auto* summary = child<QLabel>(&p, "CB-restore-summary");
  ASSERT_TRUE(waitFor([&] { return summary->text().contains(QStringLiteral("lee.op")); })) << summary->text().toStdString();
  ASSERT_EQ(bodies.size(), 1);
  const QByteArray& b = bodies[0];
  EXPECT_TRUE(b.contains("NCB-RESTORE-BYTES"));
  EXPECT_TRUE(b.contains("name=\"password\"\r\n\r\nBackup#Pass12"));
  EXPECT_TRUE(b.contains("name=\"current_password\"\r\n\r\nAdmin#Pass12"));
  EXPECT_TRUE(b.contains("name=\"mode\"\r\n\r\nreplace"));
  EXPECT_TRUE(b.contains("name=\"dry_run\"\r\n\r\ntrue"));
  EXPECT_EQ(summary->textFormat(), Qt::PlainText);
  EXPECT_TRUE(summary->text().contains(QStringLiteral("야간 관제")));
  EXPECT_TRUE(summary->text().contains(QStringLiteral("비밀번호")));  // 옛 비밀번호로 돌아가 다음 로그인 때 바꿔야 하는 계정
  ASSERT_TRUE(apply->isEnabled());

  // 미리 본 뒤 남긴 비밀번호는 조건을 바꾸면 지운다 — 다시 넣고 다시 미리 봐야 한다(총괄: 취소 · 조건 바꿈 · 화면 닫힘 · 로그아웃)
  const auto fill = [&] {
    child<QLineEdit>(&p, "CB-restore-password")->setText(QStringLiteral("Backup#Pass12"));
    child<QLineEdit>(&p, "CB-restore-current")->setText(QStringLiteral("Admin#Pass12"));
  };
  const auto cleared = [&] {
    return child<QLineEdit>(&p, "CB-restore-password")->text().isEmpty() && child<QLineEdit>(&p, "CB-restore-current")->text().isEmpty();
  };
  mode->setCurrentIndex(mode->findData(QStringLiteral("merge")));
  emit mode->activated(mode->currentIndex());
  EXPECT_FALSE(apply->isEnabled());
  EXPECT_TRUE(cleared());
  mode->setCurrentIndex(mode->findData(QStringLiteral("replace")));
  emit mode->activated(mode->currentIndex());
  fill();
  preview->click();
  ASSERT_TRUE(waitFor([&] { return bodies.size() == 2 && apply->isEnabled(); }));

  // 묻고 아니라면 보내지 않고, 남긴 비밀번호도 지운다
  answer = false;
  apply->click();
  ASSERT_EQ(asked.size(), 1);
  EXPECT_TRUE(asked[0].contains(QStringLiteral("되돌릴 수 없"))) << asked[0].toStdString();
  EXPECT_EQ(bodies.size(), 2);
  EXPECT_TRUE(cleared());
  EXPECT_FALSE(apply->isEnabled());

  // 화면이 닫히면(숨김 — 로그아웃 때 dropBuiltPages 도 먼저 숨긴다) 지운다
  fill();
  preview->click();
  ASSERT_TRUE(waitFor([&] { return bodies.size() == 3 && apply->isEnabled(); }));
  p.show();
  p.hide();
  EXPECT_TRUE(cleared());
  EXPECT_FALSE(apply->isEnabled());
  // 파일 바이트 · 요약도 남기지 않는다(리뷰2 695d MINOR) — 다시 고르고 넣어야 한다
  EXPECT_EQ(child<QLabel>(&p, "CB-restore-name")->text(), QStringLiteral("고른 파일 없음"));
  EXPECT_TRUE(summary->text().isEmpty());
  EXPECT_FALSE(preview->isEnabled());
  child<QPushButton>(&p, "CB-restore-file")->click();

  fill();
  preview->click();
  ASSERT_TRUE(waitFor([&] { return bodies.size() == 4 && apply->isEnabled(); }));
  answer = true;
  apply->click();
  ASSERT_TRUE(waitFor([&] { return bodies.size() == 5; }));
  EXPECT_TRUE(bodies[4].contains("name=\"dry_run\"\r\n\r\nfalse"));
  ASSERT_TRUE(waitFor([&] { return child<QLabel>(&p, "CB-status")->text().contains(QStringLiteral("복원했습니다")); }));
  EXPECT_TRUE(child<QLineEdit>(&p, "CB-restore-password")->text().isEmpty());
  EXPECT_TRUE(child<QLineEdit>(&p, "CB-restore-current")->text().isEmpty());
  EXPECT_FALSE(apply->isEnabled());

  // 오류: 재인증 실패 · 다른 노드의 백업
  child<QLineEdit>(&p, "CB-restore-password")->setText(QStringLiteral("Backup#Pass12"));
  child<QLineEdit>(&p, "CB-restore-current")->setText(QStringLiteral("wrong"));
  status = 401;
  error_body = {{"error", {{"code", "reauth_required"}, {"message", "재인증이 필요하다"}}}};
  preview->click();
  ASSERT_TRUE(waitFor([&] { return summary->text().contains(QStringLiteral("현재 비밀번호")); })) << summary->text().toStdString();
  status = 400;
  error_body = {{"error", {{"code", "bad_request"}, {"message", "열 수 없다"}, {"details", {{"reason", "node_mac"}}}}}};
  preview->click();
  ASSERT_TRUE(waitFor([&] { return summary->text().contains(QStringLiteral("이 노드")); })) << summary->text().toStdString();
  EXPECT_FALSE(apply->isEnabled());
}

// 리뷰2 695d MINOR: 백업 파일 크기 상한(64 MiB) — 넘으면 고를 때 거절하고 읽지 않는다
TEST_F(ConfigBackupTest, RestoreRejectsOversizedFile) {
  QTemporaryDir dir;
  const QString file = dir.filePath(QStringLiteral("huge.ncb"));
  {
    QFile f(file);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    ASSERT_TRUE(f.resize(64LL * 1024 * 1024 + 1));
  }
  ConfigBackupPage::Deps d = deps();
  d.open_path = [&] { return file; };
  ConfigBackupPage p(std::move(d));
  child<QPushButton>(&p, "CB-restore-file")->click();
  EXPECT_TRUE(child<QLabel>(&p, "CB-restore-summary")->text().contains(QStringLiteral("64 MiB")));
  EXPECT_EQ(child<QLabel>(&p, "CB-restore-name")->text(), QStringLiteral("고른 파일 없음"));
  child<QLineEdit>(&p, "CB-restore-password")->setText(QStringLiteral("Backup#Pass12"));
  child<QLineEdit>(&p, "CB-restore-current")->setText(QStringLiteral("Admin#Pass12"));
  EXPECT_FALSE(child<QPushButton>(&p, "CB-restore-preview")->isEnabled());  // 파일이 없다
}

// 서버 복원 diff 는 이름이 바뀐 계정의 username 을 [옛 이름, 새 이름] 배열로 싣는다(routes_config_backup.cpp — roles · enabled 도
// [이전, 이후]). 미리 보기 · 비밀번호 초기화 목록에서 그 계정이 빠지지 않고 「옛 → 새」 로 보인다(U-054 K5 R4).
TEST_F(ConfigBackupTest, RestorePreviewShowsRenamedAccount) {
  QTemporaryDir dir;
  const QString file = dir.filePath(QStringLiteral("nvr-config-B.ncb"));
  {
    QFile f(file);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write(QByteArray("NCB-RESTORE-BYTES"));
  }
  http.route("POST", QStringLiteral("/api/v1/system/config-restore"), [&](const FakeHttpServer::Request&) {
    return Response::json(
        200, {{"ok", true},
              {"dry_run", true},
              {"mode", "merge"},
              {"changes",
               {{"users", json::array({{{"id", "u3"}, {"username", {"kim.op", "kim.ops"}}, {"change", "updated"}, {"password", true}},
                                       {{"id", "u4"}, {"username", "park.op"}, {"change", "updated"}, {"enabled", {true, false}}}})},
                {"roles", json::array()}}},
              {"password_reset", json::array({"u3"})},
              {"config_local_kept", json::array()}});
  });
  ConfigBackupPage::Deps d = deps();
  d.open_path = [&] { return file; };
  d.confirm = [](const QString&) { return true; };
  ConfigBackupPage p(std::move(d));
  child<QPushButton>(&p, "CB-restore-file")->click();
  child<QLineEdit>(&p, "CB-restore-password")->setText(QStringLiteral("Backup#Pass12"));
  child<QLineEdit>(&p, "CB-restore-current")->setText(QStringLiteral("Admin#Pass12"));
  auto* mode = child<QComboBox>(&p, "CB-restore-mode");
  mode->setCurrentIndex(mode->findData(QStringLiteral("merge")));
  ASSERT_TRUE(child<QPushButton>(&p, "CB-restore-preview")->isEnabled());
  child<QPushButton>(&p, "CB-restore-preview")->click();
  auto* summary = child<QLabel>(&p, "CB-restore-summary");
  ASSERT_TRUE(waitFor([&] { return summary->text().contains(QStringLiteral("park.op")); })) << summary->text().toStdString();
  // 기대 글은 매크로 밖에서 만든다 — 문자열 안의 짝 없는 괄호가 MSVC 매크로 인자에서 C1057 을 냈다
  const QString renamed = QStringLiteral("계정 2개 — kim.op → kim.ops(");
  EXPECT_TRUE(summary->text().contains(renamed)) << summary->text().toStdString();
  // 비밀번호 초기화 줄도 id(u3)가 아니라 새 이름
  const QString reset = QStringLiteral("— kim.ops(세션이 끊깁니다)");
  EXPECT_TRUE(summary->text().contains(reset)) << summary->text().toStdString();
}
