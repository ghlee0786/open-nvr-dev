// 로그인 화면 S0 · 화면 잠금 · 조작 잠금 덮개(S1-18) 시험 — 규칙 · 화면 상태 · 대화 상자 · 잠금 관리자(가짜 서버).
// 다른 빌드 · 시험과 함께 돌 수 있으므로 비동기 결과는 모두 조건 대기(waitUntil) + 넉넉한 상한(kWaitMs)으로 본다.
#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QShortcutEvent>
#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "app/login_dialog.h"
#include "common/paths.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/login/lock_manager.h"
#include "screens/login/login_rules.h"
#include "screens/login/login_screen.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::login;
using nlohmann::json;
using test::FakeHttpServer;
using test::waitUntil;
using Response = FakeHttpServer::Response;
using State = net::SessionManager::State;

namespace {

constexpr int kWaitMs = 30000;
const QString kPassword = QStringLiteral("Old-pass-1!");

template <class T = QWidget>
T* child(QObject* root, const char* name) {
  return root ? root->findChild<T*>(QString::fromLatin1(name)) : nullptr;
}

QString loginState(QWidget* screen) { return screen->property("loginState").toString(); }

class LoginTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  }
};

}  // namespace

// ---- 규칙 ----

TEST_F(LoginTest, ClassifiesServerFailures) {
  // 서버 오류 형식: {"error":{"code","message","details":{…}}}
  LoginFailure f = classifyFailure(401, QStringLiteral("invalid_credentials"), QStringLiteral("틀렸다"),
                                   json{{"error", {{"code", "invalid_credentials"}, {"details", {{"remaining", 2}}}}}});
  EXPECT_EQ(f.kind, LoginFailure::Kind::BadCredentials);
  EXPECT_EQ(f.remaining, 2);
  EXPECT_EQ(badCredentialsText(f.remaining), QStringLiteral("✕ 비밀번호가 맞지 않습니다 (3/5)"));
  // 본문 없이(로그인 실패는 코드 · 상태만 넘어온다) — 횟수는 빼고 쓴다
  f = classifyFailure(401, QStringLiteral("unauthorized"), {});
  EXPECT_EQ(f.kind, LoginFailure::Kind::BadCredentials);
  EXPECT_EQ(badCredentialsText(f.remaining), QStringLiteral("✕ 비밀번호가 맞지 않습니다"));

  f = classifyFailure(423, QStringLiteral("account_locked"), {},
                      json{{"error", {{"code", "account_locked"}, {"details", {{"locked_until_us", 1'761'230'000'000'000}}}}}});
  EXPECT_EQ(f.kind, LoginFailure::Kind::Locked);
  EXPECT_EQ(f.locked_until_us, 1'761'230'000'000'000);

  EXPECT_EQ(classifyFailure(0, QStringLiteral("tls_mismatch"), {}).kind, LoginFailure::Kind::Fingerprint);
  EXPECT_EQ(classifyFailure(0, QStringLiteral("tls_untrusted"), {}).kind, LoginFailure::Kind::Fingerprint);
  f = classifyFailure(0, QStringLiteral("network"), QStringLiteral("연결 실패"));
  EXPECT_EQ(f.kind, LoginFailure::Kind::Other);
  EXPECT_EQ(f.message, QStringLiteral("연결 실패"));

  EXPECT_EQ(remainingText(552'000'000, 0), QStringLiteral("9:12"));
  EXPECT_EQ(remainingText(551'500'000, 0), QStringLiteral("9:12"));  // 올림
  EXPECT_EQ(remainingText(3'900'000'000, 0), QStringLiteral("1:05:00"));
  EXPECT_EQ(remainingText(0, 5), QStringLiteral("0:00"));
}

TEST_F(LoginTest, RecentServersKnownNodesAndIdleOverride) {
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
  ASSERT_EQ(knownNodes().size(), 2);
  EXPECT_EQ(knownNodes()[1].role, QStringLiteral("standby"));

  // 서버 칸: 최근 목록이 펼침에 있고, 고른 서버가 그 클러스터의 노드일 때만 노드 줄이 보인다
  LoginScreen s;
  s.show();
  EXPECT_EQ(child<QComboBox>(&s, "loginServers")->count(), kMaxRecent);
  s.setServers({QStringLiteral("http://b:1")});
  auto* line = child<QLabel>(&s, "S0-01-nodes");
  EXPECT_TRUE(line->isVisible());
  EXPECT_TRUE(line->text().contains(QStringLiteral("Active NODE-A")));
  EXPECT_TRUE(line->text().contains(QStringLiteral("Standby NODE-B")));
  s.setServers({QStringLiteral("http://other:1")});
  EXPECT_FALSE(line->isVisible());

  EXPECT_FALSE(idleLockMinutesOverride().has_value());
  QSettings(appDataDir() + QStringLiteral("/client.ini"), QSettings::IniFormat).setValue(QStringLiteral("lock/idle_minutes"), 0);
  EXPECT_EQ(idleLockMinutesOverride(), 0);
}

// ---- 화면 상태 ----

TEST_F(LoginTest, SignInStates) {
  LoginScreen s;
  s.resize(1280, 800);
  s.show();
  EXPECT_EQ(s.objectName(), QStringLiteral("S0"));
  EXPECT_EQ(s.property("mode").toString(), QStringLiteral("signin"));
  EXPECT_EQ(loginState(&s), QStringLiteral("idle"));
  for (const char* id : {"S0-01", "S0-02", "loginServers", "loginUser", "loginPassword", "loginSubmit"})
    EXPECT_TRUE(child(&s, id) && child(&s, id)->isVisible()) << id;

  // 로그인 중 · 서버 전환 중 — 입력 · 버튼을 막고 아래 줄에 알린다
  s.setStatus(LoginScreen::Status::Busy);
  EXPECT_EQ(loginState(&s), QStringLiteral("busy"));
  EXPECT_TRUE(child(&s, "S0-status")->isVisible());
  EXPECT_EQ(child<QLabel>(&s, "S0-status")->text(), QStringLiteral("로그인 중…"));
  EXPECT_FALSE(child(&s, "loginPassword")->isEnabled());
  EXPECT_FALSE(child(&s, "loginSubmit")->isEnabled());
  s.setStatus(LoginScreen::Status::Switching);
  EXPECT_EQ(loginState(&s), QStringLiteral("switching"));
  EXPECT_TRUE(child<QLabel>(&s, "S0-status")->text().startsWith(QStringLiteral("서버 전환 중")));
  s.setStatus(LoginScreen::Status::Idle);
  EXPECT_FALSE(child(&s, "S0-status")->isVisible());
  EXPECT_TRUE(child(&s, "loginSubmit")->isEnabled());

  // 실패(S0-03) — 비밀번호를 다시 치면 거둔다
  LoginFailure bad;
  bad.kind = LoginFailure::Kind::BadCredentials;
  bad.remaining = 2;
  s.setFailure(bad);
  EXPECT_EQ(loginState(&s), QStringLiteral("bad_credentials"));
  EXPECT_EQ(child<QLabel>(&s, "S0-03")->text(), QStringLiteral("✕ 비밀번호가 맞지 않습니다 (3/5)"));
  EXPECT_EQ(child(&s, "loginPassword")->property("state").toString(), QStringLiteral("error"));
  QTest::keyClicks(child(&s, "loginPassword"), QStringLiteral("x"));
  EXPECT_EQ(loginState(&s), QStringLiteral("idle"));
  EXPECT_FALSE(child(&s, "S0-03")->isVisible());

  // 계정 잠김 — 풀리는 시각까지 로그인 버튼을 끄고, 시각이 지나면 거둔다
  qint64 now = 1'000'000'000'000;
  s.setClock([&] { return now; });
  LoginFailure locked;
  locked.kind = LoginFailure::Kind::Locked;
  locked.locked_until_us = now + 552'000'000;
  s.setFailure(locked);
  EXPECT_EQ(loginState(&s), QStringLiteral("locked"));
  EXPECT_TRUE(child(&s, "S0-03-locked")->isVisible());
  EXPECT_TRUE(child<QLabel>(&s, "S0-03-until")->text().endsWith(QStringLiteral("남은 9:12")));
  EXPECT_FALSE(child(&s, "loginSubmit")->isEnabled());
  now += 600'000'000;
  s.setClock([&] { return now; });
  EXPECT_EQ(loginState(&s), QStringLiteral("idle"));
  EXPECT_TRUE(child(&s, "loginSubmit")->isEnabled());

  // 인증서 지문 경고
  LoginFailure print;
  print.kind = LoginFailure::Kind::Fingerprint;
  print.message = QStringLiteral("서버 인증서 지문이 기억한 것과 다르다");
  s.setFailure(print);
  EXPECT_EQ(loginState(&s), QStringLiteral("fingerprint"));
  EXPECT_TRUE(child(&s, "S0-01-fingerprint")->isVisible());
  EXPECT_TRUE(child<QLabel>(&s, "S0-01-fingerprint-text")->text().startsWith(print.message));
  EXPECT_FALSE(child(&s, "S0-03")->isVisible());
}

TEST_F(LoginTest, DialogKeepsApiAndReturnSignsIn) {
  app::LoginDialog d;
  d.setServers({QStringLiteral("http://a:1"), QStringLiteral("http://b:1")});
  d.setUser(QStringLiteral("kim"));
  d.show();
  QSignalSpy accepted(&d, &QDialog::accepted);
  QTest::keyClicks(child(&d, "loginPassword"), QStringLiteral("secret"));
  QTest::keyClick(child(&d, "loginPassword"), Qt::Key_Return);
  ASSERT_EQ(accepted.count(), 1);
  EXPECT_EQ(d.servers(), (QStringList{QStringLiteral("http://a:1"), QStringLiteral("http://b:1")}));
  EXPECT_EQ(d.user(), QStringLiteral("kim"));
  EXPECT_EQ(d.password(), QStringLiteral("secret"));
  EXPECT_EQ(recentServers().value(0), QStringLiteral("http://a:1, http://b:1"));
  // 비밀번호는 디스크에 없다
  QFile ini(appDataDir() + QStringLiteral("/client.ini"));
  ASSERT_TRUE(ini.open(QIODevice::ReadOnly));
  EXPECT_FALSE(ini.readAll().contains("secret"));

  // 사용자가 비면 받지 않는다
  app::LoginDialog empty;
  empty.setServers({QStringLiteral("http://a:1")});
  empty.show();
  QSignalSpy no(&empty, &QDialog::accepted);
  QTest::keyClick(child(&empty, "loginPassword"), Qt::Key_Return);
  EXPECT_EQ(no.count(), 0);
  EXPECT_EQ(loginState(empty.screen()), QStringLiteral("other"));
}

TEST_F(LoginTest, DialogErrorUsesRememberedFailureCode) {
  const auto shown = [](const net::ApiError& e, const QString& text) {
    app::LoginDialog::rememberFailure(e);
    app::LoginDialog d;
    d.setError(text);
    return loginState(d.screen());
  };
  // main.cpp 가 넘기는 문장("로그인하지 못했다: <서버 문장>")에 그 실패의 문장이 들어 있을 때만 코드를 쓴다
  EXPECT_EQ(shown({401, QStringLiteral("invalid_credentials"), QStringLiteral("틀렸다")}, QStringLiteral("로그인하지 못했다: 틀렸다")),
            QStringLiteral("bad_credentials"));
  EXPECT_EQ(shown({423, QStringLiteral("account_locked"), QStringLiteral("잠겼다")}, QStringLiteral("로그인하지 못했다: 잠겼다")),
            QStringLiteral("locked"));
  EXPECT_EQ(shown({0, QStringLiteral("tls_mismatch"), QStringLiteral("지문이 다르다")}, QStringLiteral("로그인하지 못했다: 지문이 다르다")),
            QStringLiteral("fingerprint"));
  EXPECT_EQ(shown({401, QStringLiteral("invalid_credentials"), QStringLiteral("틀렸다")}, QStringLiteral("다른 오류")),
            QStringLiteral("other"));
  // 한 번 쓰면 지운다
  app::LoginDialog d;
  d.setError(QStringLiteral("로그인하지 못했다: 틀렸다"));
  EXPECT_EQ(loginState(d.screen()), QStringLiteral("other"));
  d.setError({});
  EXPECT_EQ(loginState(d.screen()), QStringLiteral("idle"));
}

// ---- 잠금 관리자 ----

namespace {

class LockTest : public LoginTest {
 protected:
  void SetUp() override {
    LoginTest::SetUp();
    actions::registerDefaults(registry);
    for (const actions::ActionDef& d : registry.all()) window.addAction(registry.action(d.id));
    ASSERT_TRUE(server.listen());
    server.route("POST", "/api/v1/auth/login", [this](const FakeHttpServer::Request& r) {
      ++logins;
      last_user = QString::fromStdString(r.json().value("user", ""));
      return Response::json(200, {{"token", "tok"},
                                  {"user", {{"id", "u1"}, {"username", r.json().value("user", "")}}},
                                  {"session", {{"kind", "work"}, {"idle_s", 600}, {"lock_mode", lock_mode}}},
                                  {"cluster", {{"nodes", json::array()}}}});
    });
    server.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
    // 서버처럼 — 틀리면 401 invalid_credentials{remaining}, 5회째 423 account_locked{locked_until_us}
    server.route("POST", "/api/v1/auth/unlock", [this](const FakeHttpServer::Request& r) {
      if (r.json().value("password", "") == kPassword.toStdString()) return Response::json(200, json::object());
      if (++failures >= 5)
        return Response::json(423, {{"error", {{"code", "account_locked"}, {"message", "잠겼다"},
                                               {"details", {{"locked_until_us", 1'761'230'000'000'000}}}}}});
      return Response::json(401, {{"error", {{"code", "invalid_credentials"}, {"message", "틀렸다"},
                                             {"details", {{"remaining", 5 - failures}}}}}});
    });
    login(QStringLiteral("kim"));
    // 덮개 밖 위젯(타일 · 입력 칸 대신) — 주 창의 작업 공간 위에 둔다
    button = new QPushButton(QStringLiteral("타일"), &window);
    button->setObjectName(QStringLiteral("outsideButton"));
    button->setGeometry(300, 300, 300, 200);
    outside = new QLineEdit(&window);
    outside->setObjectName(QStringLiteral("outside"));
    outside->setGeometry(20, 400, 200, 28);
    window.resize(1000, 700);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
  }

  void login(const QString& user) {
    const int before = logins;
    session.login({server.url().toString()}, user, kPassword);
    ASSERT_TRUE(waitUntil([&] { return logins > before && session.state() == State::Online; }, kWaitMs));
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

  // 덮개 밖 입력이 버려지는가 — 글자 · 누름 · 단축키
  void expectOutsideBlocked() {
    outside->clear();
    QTest::keyClicks(outside, QStringLiteral("abc"));
    EXPECT_TRUE(outside->text().isEmpty());
    QSignalSpy clicked(button, &QPushButton::clicked);
    QTest::mouseClick(button, Qt::LeftButton);
    EXPECT_EQ(clicked.count(), 0);
    QAction probe;
    probe.setShortcut(QKeySequence(QStringLiteral("Ctrl+K")));
    QSignalSpy fired(&probe, &QAction::triggered);
    QShortcutEvent se(probe.shortcut(), false);
    QCoreApplication::sendEvent(&probe, &se);
    EXPECT_EQ(fired.count(), 0);
  }

  void expectOutsideWorks() {
    outside->clear();
    QTest::keyClicks(outside, QStringLiteral("abc"));
    EXPECT_EQ(outside->text(), QStringLiteral("abc"));
    QSignalSpy clicked(button, &QPushButton::clicked);
    QTest::mouseClick(button, Qt::LeftButton);
    EXPECT_EQ(clicked.count(), 1);
  }

  FakeHttpServer server;
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  QPushButton* button = nullptr;
  QLineEdit* outside = nullptr;
  int logins = 0;
  int failures = 0;
  std::string lock_mode = "screen";
  QString last_user;
};

}  // namespace

TEST_F(LockTest, InstallRegistersIntentsAndUsesDefaultAction) {
  screens::installLogin(ctx());
  EXPECT_TRUE(host.hasIntent(QStringLiteral("session.lock")));
  EXPECT_TRUE(host.hasIntent(QStringLiteral("session.controlLock")));
  EXPECT_TRUE(host.menuActions(QStringLiteral("파일")).contains(QStringLiteral("app.lock")));
  EXPECT_EQ(registry.key(QStringLiteral("app.lock")), QKeySequence(QStringLiteral("Ctrl+Alt+L")));
  auto* locks = host.findChild<LockManager*>(QStringLiteral("lockManager"));
  ASSERT_TRUE(locks);
  // 서버 정책의 유휴 시간(session.idle_s 600)
  EXPECT_EQ(locks->idleIntervalMs(), 600 * 1000);

  // Ctrl+Alt+L(기본 동작 app.lock) → 주 창 전체를 덮는 화면 잠금
  window.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&window));
  QTest::keyClick(button, Qt::Key_L, Qt::ControlModifier | Qt::AltModifier);
  ASSERT_EQ(locks->kind(), LockManager::Kind::Screen);
  EXPECT_EQ(locks->overlay()->objectName(), QStringLiteral("S0-lock"));
  EXPECT_EQ(locks->overlay()->parentWidget(), host.overlayParent());
  EXPECT_EQ(locks->overlay()->geometry(), window.rect());
}

TEST_F(LockTest, ScreenLockCoversWindowAndUnlocksOnlyWithPassword) {
  LockManager locks(ctx());
  QSignalSpy changed(&locks, &LockManager::lockChanged);
  host.invoke(QStringLiteral("session.lock"));
  ASSERT_EQ(locks.kind(), LockManager::Kind::Screen);
  QPointer<QWidget> cover = locks.overlay();
  ASSERT_EQ(cover->objectName(), QStringLiteral("S0-lock"));
  auto* screen = child<LoginScreen>(cover, "S0");
  ASSERT_TRUE(screen);
  EXPECT_EQ(screen->property("mode").toString(), QStringLiteral("lock"));
  EXPECT_TRUE(child<QLabel>(screen, "S0-06-user")->text().startsWith(QStringLiteral("kim · ")));
  // 영상(주 창 내용)을 가린다 — 창 어디를 눌러도 덮개다
  EXPECT_EQ(cover->geometry(), window.rect());
  EXPECT_TRUE(cover->testAttribute(Qt::WA_StyledBackground));
  for (const QPoint p : {QPoint(5, 5), window.rect().center(), QPoint(window.width() - 5, window.height() - 5)}) {
    QWidget* hit = window.childAt(p);
    EXPECT_TRUE(hit == cover || cover->isAncestorOf(hit)) << p.x() << "," << p.y();
  }
  expectOutsideBlocked();

  // 주 창에 Return 단축키(타일 최대화 같은)가 있어도 덮개 안 비밀번호 칸이 Return 을 받는다
  QAction enter(&window);
  enter.setShortcut(QKeySequence(Qt::Key_Return));
  enter.setShortcutContext(Qt::ApplicationShortcut);
  window.addAction(&enter);
  QSignalSpy entered(&enter, &QAction::triggered);

  // 틀리면 서버의 남은 횟수로 안내하고 잠금은 그대로. 세션 REST 의 401 재로그인을 타지 않는다.
  auto* password = child<QLineEdit>(screen, "S0-06-password");
  QTest::keyClicks(password, QStringLiteral("wrong"));
  QTest::keyClick(password, Qt::Key_Return);
  ASSERT_TRUE(waitUntil([&] { return child(screen, "S0-06-error")->isVisible(); }, kWaitMs));
  EXPECT_EQ(child<QLabel>(screen, "S0-06-error")->text(), QStringLiteral("✕ 비밀번호가 맞지 않습니다 (1/5)"));
  EXPECT_EQ(server.requests("POST", QStringLiteral("/api/v1/auth/unlock")).size(), 1);
  EXPECT_EQ(server.requests("POST", QStringLiteral("/api/v1/auth/unlock"))[0].header("Authorization"), "Bearer tok");
  EXPECT_EQ(logins, 1);
  EXPECT_EQ(entered.count(), 0);
  EXPECT_EQ(locks.kind(), LockManager::Kind::Screen);
  EXPECT_TRUE(password->text().isEmpty());

  // 조작 잠금 의도는 화면 잠금을 풀지 않는다
  host.invoke(QStringLiteral("session.controlLock"), {{QStringLiteral("on"), false}});
  EXPECT_EQ(locks.kind(), LockManager::Kind::Screen);

  QTest::keyClicks(password, kPassword);
  QTest::mouseClick(child(screen, "S0-06-unlock"), Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return !locks.isLocked(); }, kWaitMs));
  EXPECT_EQ(server.requests("POST", QStringLiteral("/api/v1/auth/unlock")).last().json().value("password", ""),
            kPassword.toStdString());
  EXPECT_EQ(changed.count(), 2);
  ASSERT_TRUE(waitUntil([&] { return cover.isNull(); }, kWaitMs));
  expectOutsideWorks();
}

TEST_F(LockTest, LockedAccountAndMissingEndpoint) {
  LockManager locks(ctx());
  locks.lockScreen();
  auto* screen = child<LoginScreen>(locks.overlay(), "S0");
  auto* password = child<QLineEdit>(screen, "S0-06-password");
  failures = 4;  // 다음 실패가 5회째
  QTest::keyClicks(password, QStringLiteral("wrong"));
  QTest::keyClick(password, Qt::Key_Return);
  ASSERT_TRUE(waitUntil([&] { return child(screen, "S0-06-error")->isVisible(); }, kWaitMs));
  EXPECT_TRUE(child<QLabel>(screen, "S0-06-error")->text().startsWith(QStringLiteral("✕ 계정 잠김 · ")));

  // 해제 기능이 없는 서버(404) → 서버 준비 중, 잠금은 그대로(다른 계정으로 로그인으로 나간다)
  server.route("POST", "/api/v1/auth/unlock", [](const auto&) {
    return Response::error(404, QStringLiteral("not_found"), QStringLiteral("없다"));
  });
  QTest::keyClicks(password, kPassword);
  QTest::keyClick(password, Qt::Key_Return);
  ASSERT_TRUE(waitUntil([&] { return child<QLabel>(screen, "S0-06-error")->text().contains(QStringLiteral("서버 준비 중")); },
                        kWaitMs));
  EXPECT_TRUE(locks.isLocked());
  EXPECT_TRUE(child(screen, "S0-06-switch")->isVisible());
}

TEST_F(LockTest, IdleLocksWithInjectedInterval) {
  LockManager locks(ctx());
  QSignalSpy changed(&locks, &LockManager::lockChanged);
  locks.setIdleIntervalMs(200);
  ASSERT_TRUE(waitUntil([&] { return locks.isLocked(); }, kWaitMs));
  EXPECT_EQ(locks.kind(), LockManager::Kind::Screen);
  EXPECT_EQ(locks.overlay()->objectName(), QStringLiteral("S0-lock"));
  EXPECT_EQ(changed.count(), 1);
}

TEST_F(LockTest, IdleUsesControlLockForOperationSessions) {
  lock_mode = "operation";
  login(QStringLiteral("kim"));
  LockManager locks(ctx());
  locks.setIdleIntervalMs(200);
  ASSERT_TRUE(waitUntil([&] { return locks.isLocked(); }, kWaitMs));
  EXPECT_EQ(locks.kind(), LockManager::Kind::Control);
  EXPECT_EQ(locks.overlay()->objectName(), QStringLiteral("S1-18"));
}

TEST_F(LockTest, ControlLockKeepsVideoVisibleAndBlocksInput) {
  LockManager locks(ctx());
  const QPoint below = button->geometry().center();
  const QColor before = window.grab().toImage().pixelColor(below);
  host.invoke(QStringLiteral("session.controlLock"), {{QStringLiteral("on"), true}});
  ASSERT_EQ(locks.kind(), LockManager::Kind::Control);
  QWidget* cover = locks.overlay();
  EXPECT_EQ(cover->objectName(), QStringLiteral("S1-18"));
  EXPECT_EQ(cover->parentWidget(), host.overlayParent());
  EXPECT_EQ(cover->geometry(), window.rect());
  // 띠는 AppBar 바로 아래 한 줄
  QWidget* bar = child(cover, "S1-18-bar");
  EXPECT_GE(bar->y(), window.appBar()->height());
  EXPECT_LT(bar->height(), 80);
  // 띠 밖은 투명 — 아래 내용(영상)이 그대로 보인다
  EXPECT_EQ(window.grab().toImage().pixelColor(below), before);
  // 그래도 누르는 자리는 덮개다(타일을 누를 수 없다)
  QWidget* hit = window.childAt(below);
  EXPECT_TRUE(hit == cover || cover->isAncestorOf(hit));
  expectOutsideBlocked();

  // {on:false} 는 풀지 않고 해제 칸으로 데려간다
  auto* password = child<QLineEdit>(cover, "S1-18-password");
  host.invoke(QStringLiteral("session.controlLock"), {{QStringLiteral("on"), false}});
  EXPECT_EQ(locks.kind(), LockManager::Kind::Control);
  EXPECT_EQ(window.focusWidget(), password);

  QTest::keyClicks(password, QStringLiteral("nope"));
  QTest::keyClick(password, Qt::Key_Return);
  ASSERT_TRUE(waitUntil([&] { return child(cover, "S1-18-error")->isVisible(); }, kWaitMs));
  EXPECT_EQ(child<QLabel>(cover, "S1-18-error")->text(), QStringLiteral("✕ 비밀번호가 맞지 않습니다 (1/5)"));
  EXPECT_TRUE(locks.isLocked());
  QTest::keyClicks(password, kPassword);
  QTest::mouseClick(child(cover, "S1-18-unlock"), Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return !locks.isLocked(); }, kWaitMs));
  expectOutsideWorks();
}

TEST_F(LockTest, ScreenLockReplacesControlLock) {
  LockManager locks(ctx());
  locks.setControlLock(true);
  ASSERT_EQ(locks.kind(), LockManager::Kind::Control);
  locks.setControlLock(true);  // 다시 걸어도 그대로
  EXPECT_EQ(locks.kind(), LockManager::Kind::Control);
  locks.lockScreen();
  EXPECT_EQ(locks.kind(), LockManager::Kind::Screen);
  EXPECT_EQ(locks.overlay()->objectName(), QStringLiteral("S0-lock"));
  locks.setControlLock(true);  // 화면 잠금이 더 많이 막는다
  EXPECT_EQ(locks.kind(), LockManager::Kind::Screen);
}

TEST_F(LockTest, SignInAsAnotherUser) {
  LockManager locks(ctx());
  locks.lockScreen();
  QWidget* cover = locks.overlay();
  auto* screen = child<LoginScreen>(cover, "S0");
  QTest::mouseClick(child(screen, "S0-06-switch"), Qt::LeftButton);
  ASSERT_TRUE(child(screen, "S0-06-confirm")->isVisible());
  QTest::mouseClick(child(screen, "S0-06-cancel"), Qt::LeftButton);
  EXPECT_FALSE(child(screen, "S0-06-confirm")->isVisible());
  EXPECT_EQ(session.state(), State::Online);
  QTest::mouseClick(child(screen, "S0-06-switch"), Qt::LeftButton);
  QTest::mouseClick(child(screen, "S0-06-logout"), Qt::LeftButton);
  EXPECT_EQ(session.state(), State::LoggedOut);

  // 로그인 대화 상자(덮개 위) — 서버는 지금 노드, 사용자는 새로
  auto* dialog = cover->findChild<app::LoginDialog*>();
  ASSERT_TRUE(dialog);
  ASSERT_TRUE(waitUntil([&] { return dialog->isVisible(); }, kWaitMs));
  EXPECT_TRUE(dialog->servers().value(0).endsWith(QStringLiteral(":%1").arg(server.port())))
      << dialog->servers().value(0).toStdString();
  QTest::keyClicks(child(dialog, "loginUser"), QStringLiteral("park"));
  QTest::keyClicks(child(dialog, "loginPassword"), kPassword);
  QTest::keyClick(child(dialog, "loginPassword"), Qt::Key_Return);
  EXPECT_FALSE(locks.isLocked());
  ASSERT_TRUE(waitUntil([&] { return logins == 2 && session.state() == State::Online; }, kWaitMs));
  EXPECT_EQ(last_user, QStringLiteral("park"));
  expectOutsideWorks();
}

TEST_F(LockTest, ShowsSwitchingWhileFailingOver) {
  LockManager locks(ctx());
  locks.lockScreen();
  auto* screen = child<LoginScreen>(locks.overlay(), "S0");
  ASSERT_TRUE(waitUntil([&] { return server.sseClientCount() > 0; }, kWaitMs));
  server.close();  // SSE 가 끊기면 세션이 장애 조치(다시 연결 중)로 간다
  ASSERT_TRUE(waitUntil([&] { return loginState(screen) == QLatin1String("switching"); }, kWaitMs));
  EXPECT_FALSE(child(screen, "S0-06-unlock")->isEnabled());
  ASSERT_TRUE(server.restart());
  ASSERT_TRUE(waitUntil([&] { return loginState(screen) == QLatin1String("idle"); }, kWaitMs));
  EXPECT_TRUE(child(screen, "S0-06-unlock")->isEnabled());
  EXPECT_TRUE(locks.isLocked());
}

TEST_F(LockTest, ReportsActivityAtMostEveryThirtySeconds) {
  LockManager locks(ctx());
  QTest::keyClicks(outside, QStringLiteral("abc"));
  ASSERT_TRUE(waitUntil([&] { return !server.requests("POST", QStringLiteral("/api/v1/auth/activity")).isEmpty(); }, kWaitMs));
  // 30초 안의 입력은 보내지 않는다 — 뒤에 보낸 확인용 요청이 도착할 때까지 activity 가 하나뿐이어야 한다
  QTest::keyClicks(outside, QStringLiteral("def"));
  session.rest()->get(QStringLiteral("/api/v1/marker"), {});
  ASSERT_TRUE(waitUntil([&] { return !server.requests("GET", QStringLiteral("/api/v1/marker")).isEmpty(); }, kWaitMs));
  EXPECT_EQ(server.requests("POST", QStringLiteral("/api/v1/auth/activity")).size(), 1);
}
