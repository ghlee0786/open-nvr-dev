// S0-01 「모든 노드 불가 → 재시도 타이머, 오프라인 모드 없음」 — 연결 불가(응답 없는 network · timeout)는 카운트다운을 보이고,
// 시각이 되면 같은 입력으로 다시 로그인한다. 비밀번호가 비었으면 안내만 거둔다.
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QTest>
#include <QSignalSpy>
#include <QWidget>
#include <gtest/gtest.h>

#include "screens/login/login_rules.h"
#include "screens/login/login_screen.h"
#include "support/qt_test_util.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::login;

namespace {

QString state(const QWidget* s) { return s->property("loginState").toString(); }
// 화면 폭에 맞춰 공백을 줄바꿈으로 감싼다(setWrappedText) — 글만 본다
QString badText(const QWidget* s) {
  return s->findChild<QLabel*>(QStringLiteral("S0-03"))->text().replace(QLatin1Char('\n'), QLatin1Char(' '));
}

}  // namespace

TEST(LoginRetry, NoResponseIsUnreachable) {
  EXPECT_EQ(classifyFailure(0, QStringLiteral("network"), QStringLiteral("x")).kind, LoginFailure::Kind::Unreachable);
  EXPECT_EQ(classifyFailure(0, QStringLiteral("timeout"), QStringLiteral("x")).kind, LoginFailure::Kind::Unreachable);
  EXPECT_EQ(classifyFailure(0, QStringLiteral("tls_untrusted"), QStringLiteral("x")).kind, LoginFailure::Kind::Fingerprint);
  EXPECT_EQ(classifyFailure(503, QStringLiteral("not_active"), QStringLiteral("x")).kind, LoginFailure::Kind::Other);
  EXPECT_EQ(classifyFailure(401, QStringLiteral("invalid_credentials"), QStringLiteral("x")).kind,
            LoginFailure::Kind::BadCredentials);
}

TEST(LoginRetry, CountdownThenSignsInAgainWithSameInput) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  LoginScreen s;
  qint64 now = 1'000'000'000'000;
  s.setClock([&] { return now; });
  s.setServers({QStringLiteral("https://nvr-a:7443"), QStringLiteral("https://nvr-b:7443")});
  s.setUser(QStringLiteral("kim"));
  s.setPassword(QStringLiteral("pw-kim"));
  s.show();
  QSignalSpy again(&s, &LoginScreen::signInRequested);

  s.setFailure(classifyFailure(0, QStringLiteral("network"), QStringLiteral("연결할 수 없다")));
  EXPECT_EQ(state(&s), QStringLiteral("unreachable"));
  EXPECT_EQ(badText(&s), QStringLiteral("✕ 모든 노드에 접속할 수 없습니다 · 10초 뒤 다시 시도"));
  now += 4'000'000;
  s.setClock([&] { return now; });
  EXPECT_EQ(badText(&s), QStringLiteral("✕ 모든 노드에 접속할 수 없습니다 · 6초 뒤 다시 시도"));
  EXPECT_EQ(again.count(), 0);
  now += 6'000'000;
  s.setClock([&] { return now; });
  EXPECT_EQ(again.count(), 1);  // 같은 서버 · 사용자 · 비밀번호로
  EXPECT_EQ(state(&s), QStringLiteral("idle"));
  EXPECT_EQ(s.password(), QStringLiteral("pw-kim"));

  // 다시 실패하면 다시 센다 · 비밀번호가 없으면 안내만 거두고 로그인하지 않는다
  s.setFailure(classifyFailure(0, QStringLiteral("timeout"), QStringLiteral("시간 초과")));
  s.setPassword({});
  now += 10'000'000;
  s.setClock([&] { return now; });
  EXPECT_EQ(again.count(), 1);
  EXPECT_EQ(state(&s), QStringLiteral("idle"));
}

// 카운트다운 중 사람이 칸을 고치면(한 글자라도) 재시도를 거둔다 — 시각이 지나도 저절로 로그인하지 않는다(리뷰 83e1 B1)
TEST(LoginRetry, EditingAnyFieldCancelsRetry) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  for (const char* field : {"loginPassword", "loginUser", "servers"}) {
    LoginScreen s;
    qint64 now = 1'000'000'000'000;
    s.setClock([&] { return now; });
    s.setServers({QStringLiteral("https://nvr-a:7443")});
    s.setUser(QStringLiteral("kim"));
    s.setPassword(QStringLiteral("pw-kim"));
    s.show();
    QSignalSpy again(&s, &LoginScreen::signInRequested);
    s.setFailure(classifyFailure(0, QStringLiteral("network"), QStringLiteral("연결할 수 없다")));
    QLineEdit* edit = QLatin1String(field) == QLatin1String("servers")
                          ? s.findChild<QComboBox*>(QStringLiteral("loginServers"))->lineEdit()
                          : s.findChild<QLineEdit*>(QLatin1String(field));
    ASSERT_NE(edit, nullptr) << field;
    edit->setFocus();
    QTest::keyClick(edit, Qt::Key_X);
    EXPECT_EQ(state(&s), QStringLiteral("idle")) << field;
    now += 20'000'000;
    s.setClock([&] { return now; });
    EXPECT_EQ(again.count(), 0) << field;
  }

  // 최근 서버 목록에서 다른 서버를 고른 것(activated)도 거둔다
  LoginScreen s;
  qint64 now = 1'000'000'000'000;
  s.setClock([&] { return now; });
  s.setServers({QStringLiteral("https://nvr-a:7443")});
  s.setUser(QStringLiteral("kim"));
  s.setPassword(QStringLiteral("pw-kim"));
  QSignalSpy again(&s, &LoginScreen::signInRequested);
  s.setFailure(classifyFailure(0, QStringLiteral("network"), QStringLiteral("연결할 수 없다")));
  auto* combo = s.findChild<QComboBox*>(QStringLiteral("loginServers"));
  combo->addItem(QStringLiteral("https://other:7443"));
  combo->setCurrentIndex(combo->count() - 1);
  emit combo->activated(combo->count() - 1);
  EXPECT_EQ(state(&s), QStringLiteral("idle"));
  now += 20'000'000;
  s.setClock([&] { return now; });
  EXPECT_EQ(again.count(), 0);
}
