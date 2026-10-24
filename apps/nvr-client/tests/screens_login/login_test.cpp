// 로그인 화면 S0 · 화면 잠금 · 조작 잠금 덮개 시험 — 규칙 함수 · 화면 상태 · 대화 상자 API · 잠금 관리자(가짜 서버)
#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QShortcutEvent>
#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "app/login_dialog.h"
#include "common/json_util.h"
#include "common/paths.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/login/lock_manager.h"
#include "screens/login/login_rules.h"
#include "screens/login/login_screen.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::login;
using nlohmann::json;
using test::FakeHttpServer;
using test::waitFor;
using Response = FakeHttpServer::Response;

namespace {

template <class T = QWidget>
T* child(QObject* root, const char* name) {
  return root->findChild<T*>(QString::fromLatin1(name));
}

void setIni(const QString& key, const QVariant& value) {
  QSettings(appDataDir() + QStringLiteral("/client.ini"), QSettings::IniFormat).setValue(key, value);
}

class LoginTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  }
};

}  // namespace

// ---- 규칙 ----

TEST_F(LoginTest, ClassifyFailure) {
  LoginFailure f = classifyLoginFailure(401, json{{"error", {{"code", "bad_credentials"}, {"remaining", 2}}}});
  EXPECT_EQ(f.kind, LoginFailure::Kind::BadCredentials);
  EXPECT_EQ(f.remaining, 2);
  EXPECT_EQ(badCredentialsText(f.remaining), QStringLiteral("✕ 비밀번호가 맞지 않습니다 (3/5)"));
  // 남은 횟수를 모르는 401(지금 서버)
  f = classifyLoginFailure(401, json{{"error", {{"code", "unauthorized"}}}});
  EXPECT_EQ(f.kind, LoginFailure::Kind::BadCredentials);
  EXPECT_EQ(badCredentialsText(f.remaining), QStringLiteral("✕ 비밀번호가 맞지 않습니다"));

  // 423 — 본문 맨 위 · μs 수
  f = classifyLoginFailure(423, json{{"locked_until", 1'761'230'000'000'000}});
  EXPECT_EQ(f.kind, LoginFailure::Kind::Locked);
  EXPECT_EQ(f.locked_until_us, 1'761'230'000'000'000);
  // ISO 글자
  f = classifyLoginFailure(423, json{{"error", {{"code", "locked"}, {"locked_until", "2026-10-24T05:42:00Z"}}}});
  EXPECT_EQ(f.locked_until_us, QDateTime::fromString("2026-10-24T05:42:00Z", Qt::ISODate).toMSecsSinceEpoch() * 1000);

  f = classifyLoginFailure(0, json(), QStringLiteral("연결 실패"));
  EXPECT_EQ(f.kind, LoginFailure::Kind::Other);
  EXPECT_EQ(f.message, QStringLiteral("연결 실패"));

  EXPECT_EQ(remainingText(552'000'000, 0), QStringLiteral("9:12"));
  EXPECT_EQ(remainingText(551'500'000, 0), QStringLiteral("9:12"));  // 올림
  EXPECT_EQ(remainingText(3'900'000'000, 0), QStringLiteral("1:05:00"));
  EXPECT_EQ(remainingText(0, 5), QStringLiteral("0:00"));
}

TEST_F(LoginTest, PasswordRules) {
  PasswordRules r = checkPasswordRules(QStringLiteral("abc"), QStringLiteral("abd"));
  EXPECT_FALSE(r.length);
  EXPECT_FALSE(r.kinds);
  EXPECT_FALSE(r.match);
  r = checkPasswordRules(QStringLiteral("abcdefghi1"), QStringLiteral("abcdefghi1"));
  EXPECT_TRUE(r.length);
  EXPECT_FALSE(r.kinds);  // 특수 문자 없음
  EXPECT_TRUE(r.match);
  r = checkPasswordRules(QStringLiteral("Abcdefg1!"), QStringLiteral("Abcdefg1!"));
  EXPECT_TRUE(r.all());
  EXPECT_FALSE(checkPasswordRules({}, {}).match);
}

TEST_F(LoginTest, RecentServersAndKnownNodes) {
  EXPECT_TRUE(recentServers().isEmpty());
  rememberServers({QStringLiteral("http://a:1"), QStringLiteral("http://b:1")});
  rememberServers({QStringLiteral("http://c:1")});
  rememberServers({QStringLiteral("http://a:1"), QStringLiteral("http://b:1")});  // 앞으로 올라온다
  EXPECT_EQ(recentServers(), (QStringList{QStringLiteral("http://a:1, http://b:1"), QStringLiteral("http://c:1")}));
  for (int i = 0; i < 10; ++i) rememberServers({QStringLiteral("http://n%1:1").arg(i)});
  EXPECT_EQ(recentServers().size(), kMaxRecent);
  EXPECT_EQ(recentServers().first(), QStringLiteral("http://n9:1"));

  QFile f(appDataDir() + QStringLiteral("/nodes.json"));
  ASSERT_TRUE(f.open(QIODevice::WriteOnly));
  f.write(R"({"nodes":[{"id":"NODE-A","url":"http://a:1","role":"active"},{"id":"NODE-B","url":"http://b:1","role":"standby"}]})");
  f.close();
  const QList<KnownNode> nodes = knownNodes();
  ASSERT_EQ(nodes.size(), 2);
  EXPECT_EQ(nodes[1].id, QStringLiteral("NODE-B"));
  EXPECT_EQ(nodes[1].role, QStringLiteral("standby"));

  // 고른 서버가 그 클러스터의 노드일 때만 노드 줄이 보인다
  LoginScreen s;
  s.show();
  s.setServers({QStringLiteral("http://b:1")});
  auto* line = child(&s, "S0-01-nodes");
  EXPECT_TRUE(line->isVisible());
  EXPECT_TRUE(line->findChild<QLabel*>()->text().contains(QStringLiteral("Active NODE-A")));
  EXPECT_TRUE(line->findChild<QLabel*>()->text().contains(QStringLiteral("Standby NODE-B")));
  s.setServers({QStringLiteral("http://other:1")});
  EXPECT_FALSE(line->isVisible());
}

TEST_F(LoginTest, LockSettings) {
  EXPECT_EQ(lockMode(), LockMode::Screen);
  EXPECT_EQ(idleLockMinutes(), 30);
  setIni(QStringLiteral("lock/mode"), QStringLiteral("console"));
  setIni(QStringLiteral("lock/idle_minutes"), 0);
  EXPECT_EQ(lockMode(), LockMode::Console);
  EXPECT_EQ(idleLockMinutes(), 0);
}

TEST_F(LoginTest, StashedPasswordIsTakenOnce) {
  stashLoginPassword(QStringLiteral("pw"));
  EXPECT_EQ(takeLoginPassword(), QStringLiteral("pw"));
  EXPECT_TRUE(takeLoginPassword().isEmpty());
}

// ---- 화면 ----

TEST_F(LoginTest, SignInFailureStates) {
  LoginScreen s;
  s.show();
  EXPECT_EQ(s.objectName(), QStringLiteral("S0"));
  EXPECT_EQ(s.property("mode").toString(), QStringLiteral("signin"));
  for (const char* id : {"S0-01", "S0-02", "loginServers", "loginUser", "loginPassword", "loginSubmit"})
    EXPECT_TRUE(child(&s, id)) << id;
  auto* box = child(&s, "S0-03");
  EXPECT_FALSE(box->isVisible());

  LoginFailure bad;
  bad.kind = LoginFailure::Kind::BadCredentials;
  bad.remaining = 2;
  s.setFailure(bad);
  EXPECT_TRUE(box->isVisible());
  EXPECT_EQ(box->property("failure").toString(), QStringLiteral("bad_credentials"));
  EXPECT_EQ(child<QLabel>(&s, "S0-03-message")->text(), QStringLiteral("✕ 비밀번호가 맞지 않습니다 (3/5)"));
  EXPECT_EQ(child(&s, "loginPassword")->property("state").toString(), QStringLiteral("error"));
  // 다시 치기 시작하면 거둔다
  QTest::keyClicks(child(&s, "loginPassword"), QStringLiteral("x"));
  EXPECT_FALSE(box->isVisible());

  // 잠김: 풀릴 때까지 로그인 버튼을 끄고 남은 시간을 센다
  qint64 now = 1'000'000'000'000;
  s.setClock([&] { return now; });
  LoginFailure locked;
  locked.kind = LoginFailure::Kind::Locked;
  locked.locked_until_us = now + 552'000'000;
  s.setFailure(locked);
  EXPECT_EQ(box->property("failure").toString(), QStringLiteral("locked"));
  EXPECT_TRUE(child(&s, "S0-03-locked")->isVisible());
  EXPECT_TRUE(child<QLabel>(&s, "S0-03-until")->text().contains(QStringLiteral("남은 9:12")));
  EXPECT_FALSE(child(&s, "loginSubmit")->isEnabled());
  now += 552'000'000;
  s.setClock([&] { return now; });
  EXPECT_FALSE(box->isVisible());
  EXPECT_TRUE(child(&s, "loginSubmit")->isEnabled());
}

TEST_F(LoginTest, ChangePasswordRulesUpdateWhileTyping) {
  LoginScreen s;
  s.setMode(LoginScreen::Mode::ChangePassword);
  s.setChangeUser(QStringLiteral("kim"));
  s.show();
  EXPECT_EQ(s.property("mode").toString(), QStringLiteral("change"));
  auto* submit = child<QPushButton>(&s, "S0-05-submit");
  auto ok = [&](const char* id) { return child(&s, id)->property("ok").toBool(); };
  EXPECT_FALSE(submit->isEnabled());
  QTest::keyClicks(child(&s, "S0-05-new"), QStringLiteral("abcdefghi"));
  EXPECT_TRUE(ok("S0-05-rule-length"));
  EXPECT_FALSE(ok("S0-05-rule-kinds"));
  QTest::keyClicks(child(&s, "S0-05-new"), QStringLiteral("1!"));
  EXPECT_TRUE(ok("S0-05-rule-kinds"));
  EXPECT_FALSE(ok("S0-05-rule-match"));
  EXPECT_EQ(child<QLabel>(&s, "S0-05-rule-match")->text(), QStringLiteral("✕ 두 칸이 같지 않음"));
  QSignalSpy requested(&s, &LoginScreen::changeRequested);
  QTest::keyClicks(child(&s, "S0-05-confirm"), QStringLiteral("abcdefghi1!"));
  EXPECT_TRUE(ok("S0-05-rule-match"));
  EXPECT_TRUE(submit->isEnabled());
  QTest::mouseClick(submit, Qt::LeftButton);
  EXPECT_EQ(requested.count(), 1);
  EXPECT_EQ(s.newPassword(), QStringLiteral("abcdefghi1!"));
}

TEST_F(LoginTest, ScreenLockAsksBeforeEndingSession) {
  LoginScreen s;
  s.setMode(LoginScreen::Mode::ScreenLock);
  s.setLockInfo(QStringLiteral("kim"), QDateTime(QDate(2026, 10, 24), QTime(14, 2)).toMSecsSinceEpoch() * 1000);
  s.show();
  EXPECT_EQ(child<QLabel>(&s, "S0-06-user")->text(), QStringLiteral("kim · 14:02 부터"));
  QSignalSpy logout(&s, &LoginScreen::logoutRequested);
  QTest::mouseClick(child(&s, "S0-06-switch"), Qt::LeftButton);
  EXPECT_TRUE(child(&s, "S0-06-confirm")->isVisible());
  QTest::mouseClick(child(&s, "S0-06-cancel"), Qt::LeftButton);
  EXPECT_FALSE(child(&s, "S0-06-confirm")->isVisible());
  EXPECT_EQ(logout.count(), 0);
  QTest::mouseClick(child(&s, "S0-06-switch"), Qt::LeftButton);
  QTest::mouseClick(child(&s, "S0-06-logout"), Qt::LeftButton);
  EXPECT_EQ(logout.count(), 1);
}

TEST_F(LoginTest, DialogKeepsApiAndRemembersServer) {
  app::LoginDialog d;
  d.setServers({QStringLiteral("http://a:1"), QStringLiteral("http://b:1")});
  d.setUser(QStringLiteral("kim"));
  d.show();
  EXPECT_EQ(d.servers(), (QStringList{QStringLiteral("http://a:1"), QStringLiteral("http://b:1")}));
  EXPECT_EQ(d.user(), QStringLiteral("kim"));
  d.setError(QStringLiteral("로그인하지 못했다: 연결 실패"));
  EXPECT_EQ(child<QLabel>(&d, "S0-03-message")->text(), QStringLiteral("✕ 로그인하지 못했다: 연결 실패"));
  d.setError({});
  EXPECT_FALSE(child(&d, "S0-03")->isVisible());

  QSignalSpy accepted(&d, &QDialog::accepted);
  QTest::keyClicks(child(&d, "loginPassword"), QStringLiteral("secret"));
  QTest::keyClick(child(&d, "loginPassword"), Qt::Key_Return);
  EXPECT_EQ(accepted.count(), 1);
  EXPECT_EQ(d.password(), QStringLiteral("secret"));
  EXPECT_EQ(recentServers().value(0), QStringLiteral("http://a:1, http://b:1"));
  EXPECT_EQ(takeLoginPassword(), QStringLiteral("secret"));
  // 비밀번호는 디스크에 없다
  QFile ini(appDataDir() + QStringLiteral("/client.ini"));
  ASSERT_TRUE(ini.open(QIODevice::ReadOnly));
  EXPECT_FALSE(ini.readAll().contains("secret"));

  // 사용자가 비면 받지 않는다
  app::LoginDialog empty;
  empty.setServers({QStringLiteral("http://a:1")});
  QSignalSpy no(&empty, &QDialog::accepted);
  QTest::keyClick(child(&empty, "loginPassword"), Qt::Key_Return);
  EXPECT_EQ(no.count(), 0);
  EXPECT_EQ(child(&empty, "S0-03")->property("failure").toString(), QStringLiteral("other"));
}

// ---- 잠금 관리자 ----

namespace {

class LockTest : public LoginTest {
 protected:
  void SetUp() override {
    LoginTest::SetUp();
    ASSERT_TRUE(server.listen());
    server.route("POST", "/api/v1/auth/login", [this](const FakeHttpServer::Request& r) {
      ++logins;
      last_password = QString::fromStdString(r.json().value("password", ""));
      return Response::json(200, {{"token", "tok"},
                                  {"user", {{"id", "u1"}, {"username", "kim"}}},
                                  {"must_change_password", must_change},
                                  {"cluster", {{"nodes", json::array()}}}});
    });
    server.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
    session.login({server.url().toString()}, QStringLiteral("kim"), QStringLiteral("Old-pass-1"));
    ASSERT_TRUE(waitFor([&] { return session.state() == net::SessionManager::State::Online; }));
    outside = new QLineEdit(&window);
    outside->setObjectName(QStringLiteral("outside"));
    outside->setGeometry(20, 400, 200, 28);
    window.resize(1000, 700);
    window.show();
  }

  screens::ScreenContext ctx() {
    screens::ScreenContext c;
    c.session = &session;
    c.rest = session.rest();
    c.actions = &registry;
    c.window = &window;
    c.host = &host;
    return c;
  }

  FakeHttpServer server;
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  QLineEdit* outside = nullptr;
  int logins = 0;
  bool must_change = false;
  QString last_password;
};

}  // namespace

TEST_F(LockTest, InstallRegistersIntentsAndAction) {
  screens::installLogin(ctx());
  EXPECT_TRUE(host.hasIntent(QStringLiteral("lock.screen")));
  EXPECT_TRUE(host.hasIntent(QStringLiteral("lock.console")));
  EXPECT_EQ(registry.key(QStringLiteral("app.lock")), QKeySequence(QStringLiteral("Ctrl+Alt+L")));
  EXPECT_TRUE(host.menuActions(QStringLiteral("파일")).contains(QStringLiteral("app.lock")));
  auto* locks = host.findChild<LockManager*>(QStringLiteral("lockManager"));
  ASSERT_TRUE(locks);
  // 기본 잠금 방식 = 화면 잠금
  registry.action(QStringLiteral("app.lock"))->trigger();
  EXPECT_EQ(locks->kind(), LockManager::Kind::Screen);
  EXPECT_EQ(locks->overlay()->objectName(), QStringLiteral("S0"));
  EXPECT_EQ(locks->overlay()->geometry(), window.rect());
}

TEST_F(LockTest, ScreenLockBlocksInputAndUnlocksThroughServer) {
  LockManager locks(ctx());
  host.invoke(QStringLiteral("lock.screen"));
  ASSERT_EQ(locks.kind(), LockManager::Kind::Screen);
  auto* screen = qobject_cast<LoginScreen*>(locks.overlay());
  ASSERT_TRUE(screen);
  EXPECT_EQ(screen->property("mode").toString(), QStringLiteral("screen_lock"));
  EXPECT_TRUE(child<QLabel>(screen, "S0-06-user")->text().startsWith(QStringLiteral("kim · ")));

  // 덮개 밖 입력 · 단축키는 버린다
  QTest::keyClicks(outside, QStringLiteral("abc"));
  EXPECT_TRUE(outside->text().isEmpty());
  QAction probe;
  probe.setShortcut(QKeySequence(QStringLiteral("Ctrl+K")));
  QSignalSpy fired(&probe, &QAction::triggered);
  QShortcutEvent se(probe.shortcut(), false);
  QCoreApplication::sendEvent(&probe, &se);
  EXPECT_EQ(fired.count(), 0);

  // 주 창에 Return 단축키(타일 최대화 같은)가 있어도 덮개 안 입력 칸이 Return 을 받는다
  QAction enter(&window);
  enter.setShortcut(QKeySequence(Qt::Key_Return));
  enter.setShortcutContext(Qt::ApplicationShortcut);
  window.addAction(&enter);
  QSignalSpy entered(&enter, &QAction::triggered);

  // 서버에 해제가 없다(404) → 서버 준비 중
  QTest::keyClicks(child(screen, "S0-06-password"), QStringLiteral("Old-pass-1"));
  QTest::keyClick(child(screen, "S0-06-password"), Qt::Key_Return);
  ASSERT_TRUE(waitFor([&] { return screen->unlockState()->state() == ui::kit::ScreenState::State::ServerPending; }));
  EXPECT_EQ(server.requests("POST", "/api/v1/auth/unlock").value(0).json().value("password", ""), "Old-pass-1");
  EXPECT_EQ(entered.count(), 0);
  EXPECT_EQ(locks.kind(), LockManager::Kind::Screen);

  // 틀린 비밀번호(403) → 안내, 맞으면(200) 덮개를 거두고 입력이 다시 된다
  server.route("POST", "/api/v1/auth/unlock", [](const FakeHttpServer::Request& r) {
    if (r.json().value("password", "") != "Old-pass-1")
      return Response::error(403, "forbidden", QStringLiteral("비밀번호가 틀렸다"));
    return Response::json(200, json::object());
  });
  locks.lockScreen();  // 다시 잠가도 그대로
  screen->unlockState()->showReady();
  QTest::keyClicks(child(screen, "S0-06-password"), QStringLiteral("wrong"));
  QTest::keyClick(child(screen, "S0-06-password"), Qt::Key_Return);
  ASSERT_TRUE(waitFor([&] { return child(screen, "S0-06-error")->isVisible(); }));
  EXPECT_EQ(child<QLabel>(screen, "S0-06-error")->text(), QStringLiteral("✕ 비밀번호가 맞지 않습니다"));
  QTest::keyClicks(child(screen, "S0-06-password"), QStringLiteral("Old-pass-1"));
  QTest::keyClick(child(screen, "S0-06-password"), Qt::Key_Return);
  ASSERT_TRUE(waitFor([&] { return !locks.isLocked(); }));
  QTest::keyClicks(outside, QStringLiteral("abc"));
  EXPECT_EQ(outside->text(), QStringLiteral("abc"));
}

TEST_F(LockTest, ConsoleLockKeepsWindowVisibleAndBlocksControls) {
  setIni(QStringLiteral("lock/mode"), QStringLiteral("console"));
  LockManager locks(ctx());
  locks.lockByPolicy();
  ASSERT_EQ(locks.kind(), LockManager::Kind::Console);
  QWidget* bar = locks.overlay();
  EXPECT_EQ(bar->objectName(), QStringLiteral("S1-18"));
  // 띠 한 줄만 — 나머지 화면(영상)은 가리지 않는다
  EXPECT_EQ(bar->width(), window.width());
  EXPECT_LT(bar->height(), 60);
  EXPECT_GE(bar->y(), window.appBar()->height());
  QTest::mouseClick(outside, Qt::LeftButton);
  QTest::keyClicks(outside, QStringLiteral("abc"));
  EXPECT_TRUE(outside->text().isEmpty());

  server.route("POST", "/api/v1/auth/unlock", [](const FakeHttpServer::Request& r) {
    if (r.json().value("password", "") != "Old-pass-1")
      return Response::error(403, "forbidden", QStringLiteral("비밀번호가 틀렸다"));
    return Response::json(200, json::object());
  });
  EXPECT_FALSE(child(bar, "S1-18-password")->isVisible());
  QTest::mouseClick(child(bar, "S1-18-open"), Qt::LeftButton);
  ASSERT_TRUE(child(bar, "S1-18-password")->isVisible());
  QTest::keyClicks(child(bar, "S1-18-password"), QStringLiteral("nope"));
  QTest::mouseClick(child(bar, "S1-18-unlock"), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return child(bar, "S1-18-error")->isVisible(); }));
  QTest::keyClicks(child(bar, "S1-18-password"), QStringLiteral("Old-pass-1"));
  QTest::mouseClick(child(bar, "S1-18-unlock"), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return !locks.isLocked(); }));
}

TEST_F(LockTest, ConsoleUnlockServerPending) {
  LockManager locks(ctx());
  host.invoke(QStringLiteral("lock.console"));
  QWidget* bar = locks.overlay();
  ASSERT_TRUE(bar);
  QTest::mouseClick(child(bar, "S1-18-open"), Qt::LeftButton);
  QTest::keyClicks(child(bar, "S1-18-password"), QStringLiteral("Old-pass-1"));
  QTest::keyClick(child(bar, "S1-18-password"), Qt::Key_Return);
  ASSERT_TRUE(waitFor([&] { return bar->property("screenState").toString() == QStringLiteral("server_pending"); }));
  EXPECT_TRUE(child(bar, "S1-18-pending")->isVisible());
  EXPECT_TRUE(child(bar, "S1-18-relogin")->isVisible());
  EXPECT_TRUE(locks.isLocked());
}

TEST_F(LockTest, IdleLocks) {
  LockManager locks(ctx());
  QSignalSpy changed(&locks, &LockManager::lockChanged);
  locks.setIdleInterval(80);
  ASSERT_TRUE(waitFor([&] { return locks.isLocked(); }, 3000));
  EXPECT_EQ(locks.kind(), LockManager::Kind::Screen);
  EXPECT_EQ(changed.count(), 1);
}

TEST_F(LockTest, MustChangePasswordShowsChangeStepAndRelogsIn) {
  must_change = true;
  session.login({server.url().toString()}, QStringLiteral("kim"), QStringLiteral("Old-pass-1"));
  ASSERT_TRUE(waitFor([&] { return logins == 2 && session.state() == net::SessionManager::State::Online; }));
  stashLoginPassword(QStringLiteral("Old-pass-1"));
  LockManager locks(ctx());
  ASSERT_EQ(locks.kind(), LockManager::Kind::ChangePassword);
  auto* screen = qobject_cast<LoginScreen*>(locks.overlay());
  ASSERT_TRUE(screen);
  EXPECT_EQ(screen->property("mode").toString(), QStringLiteral("change"));
  // 변경 단계 동안에도 덮개 밖은 막힌다
  QTest::keyClicks(outside, QStringLiteral("abc"));
  EXPECT_TRUE(outside->text().isEmpty());

  server.route("POST", "/api/v1/auth/password", [this](const auto&) {
    must_change = false;
    return Response::json(200, json::object());
  });
  QTest::keyClicks(child(screen, "S0-05-new"), QStringLiteral("New-pass-1!"));
  QTest::keyClicks(child(screen, "S0-05-confirm"), QStringLiteral("New-pass-1!"));
  QTest::mouseClick(child(screen, "S0-05-submit"), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return logins == 3 && !locks.isLocked(); }));
  const json body = server.requests("POST", "/api/v1/auth/password").value(0).json();
  EXPECT_EQ(body.value("old_password", ""), "Old-pass-1");
  EXPECT_EQ(body.value("new_password", ""), "New-pass-1!");
  EXPECT_EQ(last_password, QStringLiteral("New-pass-1!"));
}

TEST_F(LockTest, ChangePasswordShowsServerRejection) {
  must_change = true;
  session.login({server.url().toString()}, QStringLiteral("kim"), QStringLiteral("Old-pass-1"));
  ASSERT_TRUE(waitFor([&] { return logins == 2 && session.state() == net::SessionManager::State::Online; }));
  LockManager locks(ctx());
  auto* screen = qobject_cast<LoginScreen*>(locks.overlay());
  ASSERT_TRUE(screen);
  server.route("POST", "/api/v1/auth/password", [](const auto&) {
    return Response::error(403, "forbidden", QStringLiteral("현재 비밀번호가 틀렸다"));
  });
  QTest::keyClicks(child(screen, "S0-05-new"), QStringLiteral("New-pass-1!"));
  QTest::keyClicks(child(screen, "S0-05-confirm"), QStringLiteral("New-pass-1!"));
  QTest::keyClick(child(screen, "S0-05-confirm"), Qt::Key_Return);
  ASSERT_TRUE(waitFor([&] { return child(screen, "S0-05-error")->isVisible(); }));
  EXPECT_EQ(child<QLabel>(screen, "S0-05-error")->text(), QStringLiteral("✕ 현재 비밀번호가 틀렸다"));
  EXPECT_EQ(locks.kind(), LockManager::Kind::ChangePassword);
}

// 비교 이미지용 — NVR_S0_GRAB_DIR 이 있을 때만 S0 의 다섯 상태를 1440×900 으로 찍는다(캔버스 상태 보기와 같은 순서).
TEST_F(LoginTest, GrabStatesForCompare) {
  const QString dir = qEnvironmentVariable("NVR_S0_GRAB_DIR");
  if (dir.isEmpty()) GTEST_SKIP() << "NVR_S0_GRAB_DIR 없음";
  QDir().mkpath(dir);
  const qint64 now = QDateTime::currentMSecsSinceEpoch() * 1000;
  auto shot = [&](const char* name, auto prepare) {
    LoginScreen s;
    s.resize(1440, 900);
    s.setServers({QStringLiteral("https://nvr-a.site.local:7443")});
    s.setUser(QStringLiteral("kim.operator"));
    prepare(s);
    s.show();
    QTest::qWait(100);
    s.grab().save(dir + QLatin1Char('/') + QString::fromLatin1(name) + QStringLiteral(".png"));
  };
  shot("idle", [](LoginScreen&) {});
  shot("fail", [](LoginScreen& s) {
    QTest::keyClicks(s.findChild<QLineEdit*>(QStringLiteral("loginPassword")), QStringLiteral("xxxxxxxxxxxx"));
    LoginFailure f;
    f.kind = LoginFailure::Kind::BadCredentials;
    f.remaining = 2;
    s.setFailure(f);
  });
  shot("locked", [&](LoginScreen& s) {
    LoginFailure f;
    f.kind = LoginFailure::Kind::Locked;
    f.locked_until_us = now + 552'000'000;
    s.setFailure(f);
  });
  shot("change", [](LoginScreen& s) {
    s.setMode(LoginScreen::Mode::ChangePassword);
    s.setChangeUser(QStringLiteral("kim.operator"));
    QTest::keyClicks(s.findChild<QLineEdit*>(QStringLiteral("S0-05-new")), QStringLiteral("Abcdefg1!x"));
    QTest::keyClicks(s.findChild<QLineEdit*>(QStringLiteral("S0-05-confirm")), QStringLiteral("Abcdefg1!"));
  });
  shot("screen", [&](LoginScreen& s) {
    s.setMode(LoginScreen::Mode::ScreenLock);
    s.setLockInfo(QStringLiteral("kim.operator"), now);
  });
}
