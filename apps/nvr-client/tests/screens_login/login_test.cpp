// 로그인 화면 S0 · 화면 잠금 · 조작 잠금 덮개(S1-18) 시험 — 규칙 · 화면 상태 · 대화 상자 · 잠금 관리자(가짜 서버).
// 다른 빌드 · 시험과 함께 돌 수 있으므로 비동기 결과는 모두 조건 대기(waitUntil) + 넉넉한 상한(kWaitMs)으로 본다.
#include <QAction>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QShortcutEvent>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTest>
#include <QToolButton>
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
  // 결정 M — 만료는 지문 확인과 다른 실패(무시 · 새로 고정 없음)
  EXPECT_EQ(classifyFailure(0, QStringLiteral("tls_expired"), {}).kind, LoginFailure::Kind::Expired);
  EXPECT_EQ(classifyFailure(0, QStringLiteral("tls_untrusted"), {}).kind, LoginFailure::Kind::Fingerprint);
  f = classifyFailure(0, QStringLiteral("network"), QStringLiteral("연결 실패"));
  EXPECT_EQ(f.kind, LoginFailure::Kind::Unreachable);  // S0-01 — 모든 노드 불가는 재시도 타이머
  EXPECT_EQ(f.message, QStringLiteral("연결 실패"));

  // V2 · R8.7: 로그인 전 실패는 401 login_failed 하나 — 사유(없는 계정 · 비밀번호 · 잠김 · 비활성 · IP)를 드러내지 않는 한 문구
  f = classifyFailure(401, QStringLiteral("login_failed"), QStringLiteral("로그인할 수 없다. 입력을 확인하거나 관리자에게 문의한다"),
                      json{{"error", {{"code", "login_failed"}, {"message", "로그인할 수 없다. 입력을 확인하거나 관리자에게 문의한다"}}}});
  EXPECT_EQ(f.kind, LoginFailure::Kind::LoginFailed);
  EXPECT_EQ(f.remaining, -1);
  EXPECT_EQ(f.locked_until_us, 0);
  EXPECT_EQ(loginFailedText(), QStringLiteral("✕ 로그인할 수 없습니다. 입력을 확인하거나 관리자에게 문의하세요(여러 번 틀리면 계정이 잠길 수 있습니다)"));

  EXPECT_EQ(remainingText(552'000'000, 0), QStringLiteral("9:12"));
  EXPECT_EQ(remainingText(551'500'000, 0), QStringLiteral("9:12"));  // 올림
  EXPECT_EQ(remainingText(3'900'000'000, 0), QStringLiteral("1:05:00"));
  EXPECT_EQ(remainingText(0, 5), QStringLiteral("0:00"));
}

// V2: login_failed 는 S0-03 에 한 문구 · 비밀번호 칸 오류 표시 · 잠김 띠 없음. 비밀번호를 다시 치면 거둔다
TEST_F(LoginTest, LoginFailedShowsOneNeutralText) {
  LoginScreen s;
  s.resize(1280, 800);
  s.show();
  s.setFailure(classifyFailure(401, QStringLiteral("login_failed"), QStringLiteral("로그인할 수 없다. 입력을 확인하거나 관리자에게 문의한다")));
  EXPECT_EQ(loginState(&s), QStringLiteral("login_failed"));
  EXPECT_TRUE(child(&s, "S0-03")->isVisible());
  EXPECT_EQ(child<QLabel>(&s, "S0-03")->text().replace(QLatin1Char('\n'), QLatin1Char(' ')), loginFailedText());  // 카드 폭에 맞춰 줄을 바꾼다
  EXPECT_FALSE(child<QLabel>(&s, "S0-03")->text().contains(QStringLiteral("비밀번호가 맞지")));
  EXPECT_FALSE(child(&s, "S0-03-locked")->isVisible());  // 잠김 띠 — 로그인 응답으로는 잠김을 모른다
  EXPECT_EQ(child(&s, "loginPassword")->property("state").toString(), QStringLiteral("error"));
  EXPECT_TRUE(child(&s, "loginSubmit")->isEnabled());
  QTest::keyClick(child(&s, "loginPassword"), Qt::Key_A);
  EXPECT_EQ(loginState(&s), QStringLiteral("idle"));
}

TEST_F(LoginTest, PasswordRulesMatchServerPolicy) {
  // 서버 passwordPolicy 와 같은 코드(PRD R8.5)
  EXPECT_TRUE(passwordViolations(QStringLiteral("Xy9#kq2Lm4"), QStringLiteral("kim.operator")).isEmpty());
  EXPECT_EQ(passwordViolations(QStringLiteral("Ab1!"), {}), (QStringList{QStringLiteral("length")}));
  EXPECT_EQ(passwordViolations(QStringLiteral("abcdefgh9!"), {}),
            (QStringList{QStringLiteral("upper"), QStringLiteral("sequence")}));
  EXPECT_TRUE(passwordViolations(QStringLiteral("Xy9#kim.operatorQ"), QStringLiteral("KIM.operator")).contains(QStringLiteral("user_id")));
  EXPECT_TRUE(passwordViolations(QStringLiteral("Xy9#kqqqLm4"), {}).contains(QStringLiteral("repeat")));
  EXPECT_TRUE(passwordViolations(QStringLiteral("Xy9#Qwe2Lm4"), {}).contains(QStringLiteral("sequence")));   // 키보드 줄
  EXPECT_TRUE(passwordViolations(QStringLiteral("Xy9#k321Lm"), {}).contains(QStringLiteral("sequence")));    // 내림
  EXPECT_FALSE(passwordViolations(QStringLiteral("Xy9#kq2Lm4"), QStringLiteral("ab")).contains(QStringLiteral("user_id")));
  EXPECT_EQ(violationText(QStringLiteral("reuse")), QStringLiteral("최근 3개 비밀번호는 다시 쓸 수 없음"));
  EXPECT_EQ(violationsOf(json{{"error", {{"code", "weak_password"}, {"details", {{"violations", {"upper", "reuse"}}}}}}}),
            (QStringList{QStringLiteral("upper"), QStringLiteral("reuse")}));
  EXPECT_TRUE(violationsOf(json::object()).isEmpty());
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
  // 안내 줄이 늘어도 카드가 따라 커져 [로그인] 이 카드 안쪽 여백(32) 안에 온전히 남는다 — 긴 서버 문장(여러 줄)도
  QWidget* card = child(&s, "loginCard");
  QWidget* submit = child(&s, "loginSubmit");
  const auto fits = [&] { return submit->mapTo(card, QPoint(0, submit->height())).y() + 32 <= card->height(); };
  EXPECT_TRUE(waitUntil(fits, kWaitMs)) << submit->mapTo(card, QPoint(0, submit->height())).y() << " / " << card->height();
  // heightForWidth 를 쓰는 위젯이 없어야 카드 높이가 맞는다(위 주석 — wrapLines)
  for (QWidget* w : card->findChildren<QWidget*>()) EXPECT_FALSE(w->isVisible() && w->hasHeightForWidth()) << w->objectName().toStdString();
  LoginFailure other;
  other.kind = LoginFailure::Kind::Other;
  other.message = QStringLiteral("등록된 관리 단말에서만 로그인할 수 있다. 관리 단말 목록은 시스템관리자가 서버 설정에서 정한다");
  const int one_line = submit->mapTo(card, QPoint()).y();
  s.setFailure(other);
  EXPECT_TRUE(waitUntil([&] { return submit->mapTo(card, QPoint()).y() > one_line && fits(); }, kWaitMs)) << submit->mapTo(card, QPoint(0, submit->height())).y() << " / " << card->height();
  EXPECT_TRUE(child<QLabel>(&s, "S0-03")->text().contains(QLatin1Char('\n')));  // 카드 너비에서 두 줄로
  EXPECT_LE(child(&s, "S0-03")->sizeHint().width(), 400 - 2 * 32);
  s.setFailure(bad);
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
  EXPECT_FALSE(child(&s, "loginSubmit")->toolTip().isEmpty());  // 비활성에는 이유 툴팁
  EXPECT_FALSE(child(&s, "loginPassword")->isEnabled());        // 캔버스: 잠긴 동안 비밀번호 칸 흐림
  now += 600'000'000;
  s.setClock([&] { return now; });
  EXPECT_EQ(loginState(&s), QStringLiteral("idle"));
  EXPECT_TRUE(child(&s, "loginSubmit")->isEnabled());
  EXPECT_TRUE(child(&s, "loginPassword")->isEnabled());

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

TEST_F(LoginTest, ThemeButtonsSwitchTheme) {
  // 캔버스 setDark · setLight
  LoginScreen s;
  s.show();
  auto buttons = child(&s, "loginTheme")->findChildren<QToolButton*>();
  ASSERT_EQ(buttons.size(), 2);
  EXPECT_TRUE(buttons[0]->isChecked());
  QTest::mouseClick(buttons[1], Qt::LeftButton);
  EXPECT_EQ(ui::ThemeManager::instance().theme(), ui::Theme::Light);
  EXPECT_TRUE(buttons[1]->isChecked());
  EXPECT_FALSE(buttons[0]->isChecked());
  QTest::mouseClick(buttons[0], Qt::LeftButton);
  EXPECT_EQ(ui::ThemeManager::instance().theme(), ui::Theme::Dark);
  EXPECT_TRUE(buttons[0]->isChecked());
  // 오른쪽 위(위 14 · 오른쪽 16)
  s.resize(1440, 900);
  QWidget* theme = child(&s, "loginTheme");
  ASSERT_TRUE(waitUntil([&] { return theme->geometry().right() == 1440 - 16 - 1; }, kWaitMs)) << theme->geometry().right();
  EXPECT_EQ(theme->y(), 14);
}

TEST_F(LoginTest, PasswordChangeStepFollowsRules) {
  LoginScreen s;
  s.resize(1440, 900);
  s.setMode(LoginScreen::Mode::Change);
  s.setChangeInfo(QStringLiteral("kim.operator"), QStringLiteral("마지막 변경 94일 전"), true);
  s.show();
  EXPECT_EQ(s.property("mode").toString(), QStringLiteral("change"));
  EXPECT_TRUE(child(&s, "S0-05")->isVisible());
  EXPECT_FALSE(child(&s, "S0-06")->isVisible());
  EXPECT_EQ(child<QLabel>(&s, "S0-05-user")->text(), QStringLiteral("kim.operator · 마지막 변경 94일 전"));
  EXPECT_TRUE(child(&s, "S0-05-old")->isVisible());  // 현재 비밀번호를 모른다
  auto* submit = child<QPushButton>(&s, "S0-05-submit");
  auto rule = [&](const char* id) { return child<QLabel>(&s, id); };
  // 비었을 때: 규칙 세 줄은 · 로, 버튼은 꺼짐 + 이유 툴팁
  EXPECT_TRUE(rule("S0-05-rule-length")->text().startsWith(QStringLiteral("· ")));
  EXPECT_FALSE(rule("S0-05-rule-repeat")->isVisible());
  EXPECT_FALSE(submit->isEnabled());
  EXPECT_FALSE(submit->toolTip().isEmpty());

  // 입력하는 대로 ✓ · ✕(캔버스: ✓ 9자 이상 · ✓ 종류 · ✕ 두 칸이 같지 않음)
  QTest::keyClicks(child(&s, "S0-05-new"), QStringLiteral("Xy9#kq2Lm4"));
  QTest::keyClicks(child(&s, "S0-05-confirm"), QStringLiteral("Xy9#kq2Lm5"));
  EXPECT_EQ(rule("S0-05-rule-length")->text(), QStringLiteral("✓ 9자 이상"));  // 캔버스 글 그대로
  EXPECT_EQ(rule("S0-05-rule-length")->property("tone").toString(), QStringLiteral("ok"));
  EXPECT_TRUE(rule("S0-05-rule-kinds")->text().startsWith(QStringLiteral("✓ ")));
  EXPECT_EQ(rule("S0-05-rule-match")->text(), QStringLiteral("✕ 두 칸이 같지 않음"));
  EXPECT_EQ(rule("S0-05-rule-match")->property("tone").toString(), QStringLiteral("err"));
  EXPECT_FALSE(submit->isEnabled());
  // 어긴 규칙만 줄이 생긴다
  QTest::keyClicks(child(&s, "S0-05-new"), QStringLiteral("aaa"));
  EXPECT_TRUE(rule("S0-05-rule-repeat")->isVisible());
  // 64자를 넘으면 첫 줄이 어긴 쪽("64자 이하")을 말한다
  child<QLineEdit>(&s, "S0-05-new")->setText(QStringLiteral("Xy9#kq2Lm4") + QString(60, QLatin1Char('z')).replace(
                                                                                 QStringLiteral("zzz"), QStringLiteral("z1x")));
  EXPECT_EQ(rule("S0-05-rule-length")->text(), QStringLiteral("✕ 64자 이하"));
  child<QLineEdit>(&s, "S0-05-new")->setText(QStringLiteral("Xy9#k"));
  EXPECT_EQ(rule("S0-05-rule-length")->text(), QStringLiteral("✕ 9자 이상"));
  child<QLineEdit>(&s, "S0-05-new")->setText(QStringLiteral("Xy9#kq2Lm4"));
  EXPECT_FALSE(rule("S0-05-rule-repeat")->isVisible());
  child<QLineEdit>(&s, "S0-05-confirm")->setText(QStringLiteral("Xy9#kq2Lm4"));
  EXPECT_EQ(rule("S0-05-rule-match")->text(), QStringLiteral("✓ 두 칸이 같음"));
  EXPECT_FALSE(submit->isEnabled());  // 현재 비밀번호가 아직 비었다
  EXPECT_EQ(submit->toolTip(), QStringLiteral("현재 비밀번호를 넣어 주세요"));
  QTest::keyClicks(child(&s, "S0-05-old"), QStringLiteral("Old-pass-1!"));
  EXPECT_TRUE(submit->isEnabled());
  EXPECT_TRUE(submit->toolTip().isEmpty());

  QSignalSpy requested(&s, &LoginScreen::changeRequested);
  QSignalSpy cancelled(&s, &LoginScreen::changeCancelled);
  QTest::mouseClick(submit, Qt::LeftButton);
  QTest::keyClick(child(&s, "S0-05-confirm"), Qt::Key_Return);
  EXPECT_EQ(requested.count(), 2);
  EXPECT_EQ(s.oldPassword(), QStringLiteral("Old-pass-1!"));
  EXPECT_EQ(s.newPassword(), QStringLiteral("Xy9#kq2Lm4"));

  // 바꾸는 중 — 입력 · 버튼을 막고 아래 줄에 알린다
  s.setStatus(LoginScreen::Status::Busy);
  EXPECT_EQ(child<QLabel>(&s, "S0-status")->text(), QStringLiteral("비밀번호 바꾸는 중…"));
  EXPECT_FALSE(submit->isEnabled());
  EXPECT_FALSE(child(&s, "S0-05-new")->isEnabled());
  s.setStatus(LoginScreen::Status::Idle);

  // 저장 실패(서버 weak_password reuse) — 입력은 그대로, 규칙 줄에 ✕, 새 비밀번호를 고치면 거둔다
  s.setChangeError(QStringLiteral("비밀번호 규칙에 맞지 않습니다"), {QStringLiteral("reuse")});
  EXPECT_EQ(loginState(&s), QStringLiteral("save_failed"));
  EXPECT_EQ(child<QLabel>(&s, "S0-05-error")->text(), QStringLiteral("✕ 비밀번호 규칙에 맞지 않습니다"));
  EXPECT_TRUE(rule("S0-05-rule-reuse")->isVisible());
  EXPECT_FALSE(submit->isEnabled());
  EXPECT_EQ(s.newPassword(), QStringLiteral("Xy9#kq2Lm4"));
  QTest::keyClick(child(&s, "S0-05-new"), Qt::Key_End);
  QTest::keyClicks(child(&s, "S0-05-new"), QStringLiteral("x"));
  EXPECT_FALSE(rule("S0-05-rule-reuse")->isVisible());
  EXPECT_EQ(loginState(&s), QStringLiteral("idle"));

  // 현재 비밀번호 틀림 — 그 칸을 비우고 오류 표시
  s.setChangeError(QStringLiteral("현재 비밀번호가 맞지 않습니다 (1/5)"), {}, true);
  EXPECT_TRUE(child<QLineEdit>(&s, "S0-05-old")->text().isEmpty());
  EXPECT_EQ(child(&s, "S0-05-old")->property("state").toString(), QStringLiteral("error"));

  // toSignin — 강제 변경(기본)이면 툴팁이 세션이 끝난다고 말한다
  EXPECT_EQ(child(&s, "S0-05-cancel")->toolTip(), QStringLiteral("로그인 화면으로 돌아갑니다(이 세션은 끝납니다)"));
  QTest::mouseClick(child(&s, "S0-05-cancel"), Qt::LeftButton);
  EXPECT_EQ(cancelled.count(), 1);
  // 만료 알림(강제 아님)이면 [취소] 는 이번만 넘어간다 — 툴팁도 그렇게
  s.setChangeInfo(QStringLiteral("kim.operator"), changeNote(false, 0, 0), false, false);
  EXPECT_EQ(child(&s, "S0-05-cancel")->toolTip(), QStringLiteral("이번에는 바꾸지 않고 계속합니다(다음 로그인 때 다시 묻습니다)"));
  EXPECT_EQ(child<QLabel>(&s, "S0-05-user")->text(), QStringLiteral("kim.operator · 마지막 변경 90일 넘음"));
  s.setChangeNote(changeNote(false, 1, 94LL * 24 * 3600 * 1'000'000 + 1));
  EXPECT_EQ(child<QLabel>(&s, "S0-05-user")->text(), QStringLiteral("kim.operator · 마지막 변경 94일 전"));
}

TEST_F(LoginTest, ChangeNoteFollowsServerData) {
  constexpr qint64 kDay = 24LL * 3600 * 1'000'000;
  const qint64 now = 1'761'230'000'000'000;
  EXPECT_EQ(changeNote(true, now - 3 * kDay, now), QStringLiteral("임시 비밀번호 · 바꿔야 들어갈 수 있습니다"));
  EXPECT_EQ(changeNote(false, now - 94 * kDay - 5, now), QStringLiteral("마지막 변경 94일 전"));
  EXPECT_EQ(changeNote(false, 0, now), QStringLiteral("마지막 변경 90일 넘음"));        // 서버가 시각을 주지 않았다
  EXPECT_EQ(changeNote(false, now + kDay, now), QStringLiteral("마지막 변경 90일 넘음"));  // 시계가 어긋난 값은 믿지 않는다
  EXPECT_EQ(violationText(QStringLiteral("length")), QStringLiteral("9자 이상"));
  EXPECT_EQ(violationText(QStringLiteral("too_long")), QStringLiteral("64자 이하"));
}

TEST_F(LoginTest, SwitchingAlsoBlocksEndSessionConfirm) {
  // 확인 띠가 열린 채 장애 조치가 시작돼도 [취소] · [로그아웃] 을 누를 수 없다(서버 전환 중 = 입력 막음)
  LoginScreen s;
  s.setMode(LoginScreen::Mode::Lock);
  s.setLockInfo(QStringLiteral("kim"), 0);
  s.show();
  QTest::mouseClick(child(&s, "S0-06-switch"), Qt::LeftButton);
  ASSERT_TRUE(child(&s, "S0-06-confirm")->isVisible());
  for (LoginScreen::Status st : {LoginScreen::Status::Switching, LoginScreen::Status::Busy}) {
    s.setStatus(st);
    EXPECT_FALSE(child(&s, "S0-06-cancel")->isEnabled());
    EXPECT_FALSE(child(&s, "S0-06-logout")->isEnabled());
    EXPECT_FALSE(child(&s, "S0-06-unlock")->isEnabled());
  }
  QSignalSpy logout(&s, &LoginScreen::logoutRequested);
  QTest::mouseClick(child(&s, "S0-06-logout"), Qt::LeftButton);
  EXPECT_EQ(logout.count(), 0);
  s.setStatus(LoginScreen::Status::Idle);
  EXPECT_TRUE(child(&s, "S0-06-cancel")->isEnabled());
  EXPECT_TRUE(child(&s, "S0-06-logout")->isEnabled());
  QTest::mouseClick(child(&s, "S0-06-logout"), Qt::LeftButton);
  EXPECT_EQ(logout.count(), 1);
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
      last_password = QString::fromStdString(r.json().value("password", ""));
      return Response::json(200, {{"token", "tok"},
                                  {"resume_secret", "sec"},
                                  {"user", {{"id", "u1"}, {"username", r.json().value("user", "")}}},
                                  {"session", {{"kind", "work"}, {"idle_s", 600}, {"lock_mode", lock_mode}}},
                                  {"must_change_password", must_change},
                                  {"password_expired", expired},
                                  {"must_rename", must_rename},
                                  {"cluster", {{"nodes", json::array()}}}});
    });
    // 세션 재개(PRD R7.7) — 끝난 세션이면 401 reauth_required
    server.route("POST", "/api/v1/auth/resume", [this](const FakeHttpServer::Request&) {
      ++resumes;
      if (session_dead) return Response::json(401, {{"error", {{"code", "reauth_required"}, {"message", "끝난 세션"}}}});
      return Response::json(200, {{"token", "tok"}, {"resume_secret", "sec"}, {"user", {{"id", "u1"}, {"username", "kim"}}},
                                  {"session", {{"kind", "work"}, {"idle_s", 600}, {"lock_mode", lock_mode}}},
                                  {"cluster", {{"nodes", json::array()}}}});
    });
    // 서버처럼 — 자기 이름 바꾸기(PUT /users/{자기 id}): 금지 이름 400 reserved_username, 있는 이름 409 conflict
    server.route("PUT", "/api/v1/users/u1", [this](const FakeHttpServer::Request& r) {
      const std::string name = r.json().value("username", "");
      if (name == "root")
        return Response::json(400, {{"error", {{"code", "reserved_username"}, {"message", "금지 이름"}, {"details", {{"field", "username"}}}}}});
      if (name == "park") return Response::json(409, {{"error", {{"code", "conflict"}, {"message", "이미 있는 username 이다"}}}});
      must_rename = false;
      return Response::json(200, {{"id", "u1"}, {"username", name}});
    });
    server.route("POST", "/api/v1/auth/logout", [](const auto&) { return Response::json(200, json::object()); });
    // 서버처럼 — 옛 비밀번호가 틀리면 401 invalid_credentials{remaining}, 직전 비밀번호면 400 weak_password{reuse}
    server.route("POST", "/api/v1/auth/password", [this](const FakeHttpServer::Request& r) {
      if (r.json().value("old_password", "") != kPassword.toStdString())
        return Response::json(401, {{"error", {{"code", "invalid_credentials"}, {"message", "틀렸다"},
                                               {"details", {{"remaining", 4}}}}}});
      if (r.json().value("new_password", "") == kPassword.toStdString())
        return Response::json(400, {{"error", {{"code", "weak_password"}, {"message", "규칙"},
                                               {"details", {{"violations", {"reuse"}}}}}}});
      must_change = false;
      return Response::json(200, json::object());
    });
    server.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
    // 서버처럼 — 화면 잠금이면 423, 조작 잠금이면 200(session.locked), 세션이 끝났으면 401
    server.route("GET", "/api/v1/me", [this](const auto&) {
      if (session_dead) return Response::error(401, "unauthorized", QStringLiteral("끝난 세션"));
      if (server_locked && lock_mode == "screen") return Response::error(423, "session_locked", QStringLiteral("세션이 잠겼다"));
      return Response::json(200, {{"user", {{"id", "u1"}}}, {"session", {{"locked", server_locked}, {"lock_mode", lock_mode}}}});
    });
    // 서버처럼 — 틀리면 401 invalid_credentials{remaining}, 5회째 423 account_locked{locked_until_us}
    server.route("POST", "/api/v1/auth/unlock", [this](const FakeHttpServer::Request& r) {
      if (r.json().value("password", "") == kPassword.toStdString()) {
        server_locked = false;
        return Response::json(200, json::object());
      }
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
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window, kWaitMs));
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
  int logins = 0, resumes = 0;
  int failures = 0;
  std::string lock_mode = "screen";
  bool must_change = false;
  bool expired = false;
  bool must_rename = false;
  bool server_locked = false, session_dead = false;
  QString last_user, last_password;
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
  ASSERT_TRUE(QTest::qWaitForWindowActive(&window, kWaitMs));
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
  QSignalSpy unlocked(&session, &net::SessionManager::unlocked);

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
  EXPECT_EQ(unlocked.count(), 0);
  EXPECT_EQ(locks.kind(), LockManager::Kind::Screen);
  EXPECT_TRUE(password->text().isEmpty());

  // 조작 잠금 의도는 화면 잠금을 풀지 않는다
  host.invoke(QStringLiteral("session.controlLock"), {{QStringLiteral("on"), false}});
  EXPECT_EQ(locks.kind(), LockManager::Kind::Screen);

  QTest::keyClicks(password, kPassword);
  QTest::mouseClick(child(screen, "S0-06-unlock"), Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return !locks.isLocked(); }, kWaitMs));
  EXPECT_EQ(unlocked.count(), 1);  // 라이브가 바로 이어지게 알린다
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

  // 캔버스 Main 조작 잠금: 처음엔 [잠금 해제] 만(unlockClosed)
  auto* password = child<QLineEdit>(cover, "S1-18-password");
  EXPECT_TRUE(child(cover, "S1-18-open")->isVisible());
  EXPECT_FALSE(password->isVisible());
  EXPECT_FALSE(child(cover, "S1-18-unlock")->isVisible());
  // openUnlock → 비밀번호(180) · [취소] · [해제]
  QTest::mouseClick(child(cover, "S1-18-open"), Qt::LeftButton);
  EXPECT_FALSE(child(cover, "S1-18-open")->isVisible());
  EXPECT_TRUE(password->isVisible());
  EXPECT_EQ(password->width(), 180);
  EXPECT_TRUE(child(cover, "S1-18-close")->isVisible());
  EXPECT_EQ(child<QPushButton>(cover, "S1-18-unlock")->text(), QStringLiteral("해제"));
  EXPECT_EQ(window.focusWidget(), password);
  // closeUnlock → 입력을 지우고 닫힌 상태로
  QTest::keyClicks(password, QStringLiteral("half"));
  QTest::mouseClick(child(cover, "S1-18-close"), Qt::LeftButton);
  EXPECT_FALSE(password->isVisible());
  EXPECT_TRUE(password->text().isEmpty());
  EXPECT_TRUE(child(cover, "S1-18-open")->isVisible());
  EXPECT_TRUE(locks.isLocked());

  // {on:false} 는 풀지 않고 해제 칸을 열어 데려간다
  host.invoke(QStringLiteral("session.controlLock"), {{QStringLiteral("on"), false}});
  EXPECT_EQ(locks.kind(), LockManager::Kind::Control);
  EXPECT_TRUE(password->isVisible());
  EXPECT_EQ(window.focusWidget(), password);

  QTest::keyClicks(password, QStringLiteral("nope"));
  QTest::keyClick(password, Qt::Key_Return);
  ASSERT_TRUE(waitUntil([&] { return child(cover, "S1-18-error")->isVisible(); }, kWaitMs));
  EXPECT_EQ(child<QLabel>(cover, "S1-18-error")->text(), QStringLiteral("✕ 비밀번호가 맞지 않습니다 (1/5)"));
  EXPECT_TRUE(locks.isLocked());
  // closeUnlock 은 오류 · 진행 줄도 거둔다 — 다시 열어도 깨끗하다
  QTest::keyClicks(password, QStringLiteral("half"));
  QTest::mouseClick(child(cover, "S1-18-close"), Qt::LeftButton);
  EXPECT_TRUE(child(cover, "S1-18-error")->isHidden());
  EXPECT_TRUE(child(cover, "S1-18-status")->isHidden());
  EXPECT_TRUE(password->text().isEmpty());
  QTest::mouseClick(child(cover, "S1-18-open"), Qt::LeftButton);
  EXPECT_TRUE(child(cover, "S1-18-error")->isHidden());
  EXPECT_TRUE(password->isVisible());
  QTest::keyClicks(password, kPassword);
  QTest::mouseClick(child(cover, "S1-18-unlock"), Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return !locks.isLocked(); }, kWaitMs));
  expectOutsideWorks();
}

TEST_F(LockTest, ControlLockSwitchAccountAsksFirst) {
  LockManager locks(ctx());
  locks.setControlLock(true);
  QWidget* cover = locks.overlay();
  QTest::mouseClick(child(cover, "S1-18-open"), Qt::LeftButton);
  // switchStart → 확인 줄, switchCancel → 해제 칸으로 돌아온다(세션 그대로)
  QTest::mouseClick(child(cover, "S1-18-switch"), Qt::LeftButton);
  EXPECT_TRUE(child(cover, "S1-18-confirm")->isVisible());
  EXPECT_FALSE(child(cover, "S1-18-password")->isVisible());
  QTest::mouseClick(child(cover, "S1-18-cancel"), Qt::LeftButton);
  EXPECT_FALSE(child(cover, "S1-18-confirm")->isVisible());
  EXPECT_TRUE(child(cover, "S1-18-password")->isVisible());
  EXPECT_EQ(session.state(), State::Online);
  // toSignin → 로그아웃 · 로그인 대화 상자
  QTest::mouseClick(child(cover, "S1-18-switch"), Qt::LeftButton);
  QTest::mouseClick(child(cover, "S1-18-logout"), Qt::LeftButton);
  EXPECT_EQ(session.state(), State::LoggedOut);
  auto* dialog = cover->findChild<app::LoginDialog*>();
  ASSERT_TRUE(dialog);
  ASSERT_TRUE(waitUntil([&] { return dialog->isVisible(); }, kWaitMs));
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
  EXPECT_TRUE(child(screen, "S0-06-switch")->isVisible());  // switchCancel 의 나머지 반 — 버튼이 돌아온다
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

// 서버만 잠갔을 때(유휴 판정이 먼저 · 다른 길) — 서버가 잠갔는지 확인하고 덮개를 띄워 풀 화면이 있게 한다
TEST_F(LockTest, ServerLockShowsCover) {
  LockManager locks(ctx());
  server_locked = true;
  session.notifyLockHint();
  session.notifyLockHint();  // 여러 곳에서 겹쳐 온다
  ASSERT_TRUE(waitUntil([&] { return locks.kind() == LockManager::Kind::Screen; }, kWaitMs));
  EXPECT_EQ(server.requests("GET", QStringLiteral("/api/v1/me")).size(), 1);
  EXPECT_EQ(server.requests("POST", QStringLiteral("/api/v1/auth/lock")).size(), 0);  // 이미 서버가 잠갔다
  auto* screen = child<LoginScreen>(locks.overlay(), "S0");
  QTest::keyClicks(child<QLineEdit>(screen, "S0-06-password"), kPassword);
  QTest::mouseClick(child(screen, "S0-06-unlock"), Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return !locks.isLocked(); }, kWaitMs));
  // 풀기 전에 떠난 요청의 늦은 423 — 서버는 이미 풀렸다. 다시 덮지 않는다.
  session.notifyLockHint();
  ASSERT_TRUE(waitUntil([&] { return server.requests("GET", QStringLiteral("/api/v1/me")).size() == 2; }, kWaitMs));
  QTest::qWait(300);
  EXPECT_FALSE(locks.isLocked());
}

TEST_F(LockTest, ServerOperationLockShowsControlCover) {
  lock_mode = "operation";
  LockManager locks(ctx());
  server_locked = true;
  session.notifyLockHint();
  ASSERT_TRUE(waitUntil([&] { return locks.kind() == LockManager::Kind::Control; }, kWaitMs));
}

// 잠긴 동안 세션이 끝나면 풀 때 입력한 비밀번호로 새로 로그인한다 — 그 전에는 저장한 비밀번호로 로그인하지 않는다
TEST_F(LockTest, UnlockAfterSessionEndedLogsInWithTypedPassword) {
  LockManager locks(ctx());
  locks.lockScreen();
  EXPECT_TRUE(session.isLocked());
  session_dead = true;
  ASSERT_TRUE(waitUntil([&] { return server.sseClientCount() > 0; }, kWaitMs));
  server.dropSseClients();
  ASSERT_TRUE(waitUntil([&] { return session.sessionEnded(); }, kWaitMs));
  QTest::qWait(1500);
  EXPECT_EQ(logins, 1);
  auto* screen = child<LoginScreen>(locks.overlay(), "S0");
  ASSERT_TRUE(waitUntil([&] { return child(screen, "S0-06-unlock")->isEnabled(); }, kWaitMs));
  auto* password = child<QLineEdit>(screen, "S0-06-password");
  QTest::keyClicks(password, kPassword);
  QTest::mouseClick(child(screen, "S0-06-unlock"), Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return !locks.isLocked(); }, kWaitMs));
  EXPECT_EQ(logins, 2);
  EXPECT_EQ(last_password, kPassword);
  EXPECT_EQ(last_user, QStringLiteral("kim"));
  EXPECT_EQ(session.state(), State::Online);
  EXPECT_FALSE(session.isLocked());
}

// U-046 카드 2a: 잠기지 않은 채 장애 조치의 재개가 거절되면(401 reauth_required) 비밀번호로 몰래 새 세션을 만들지 않고
// 지금 화면 위에 재인증 덮개(S0-lock)를 띄운다 — 입력한 비밀번호로 로그인하면 같은 화면(레이아웃)으로 돌아온다
TEST_F(LockTest, ResumeRejectedWhileUnlockedShowsReauthCover) {
  LockManager locks(ctx());
  ASSERT_FALSE(locks.isLocked());
  session_dead = true;
  ASSERT_TRUE(waitUntil([&] { return server.sseClientCount() > 0; }, kWaitMs));
  server.dropSseClients();
  ASSERT_TRUE(waitUntil([&] { return locks.kind() == LockManager::Kind::Screen; }, kWaitMs));
  EXPECT_TRUE(session.sessionEnded());
  EXPECT_GE(resumes, 1);
  EXPECT_EQ(logins, 1);  // 조용한 비밀번호 재로그인 없음
  EXPECT_EQ(locks.overlay()->objectName(), QStringLiteral("S0-lock"));
  auto* screen = child<LoginScreen>(locks.overlay(), "S0");
  ASSERT_TRUE(waitUntil([&] { return child(screen, "S0-06-unlock")->isEnabled(); }, kWaitMs));
  session_dead = false;
  QTest::keyClicks(child<QLineEdit>(screen, "S0-06-password"), kPassword);
  QTest::mouseClick(child(screen, "S0-06-unlock"), Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return !locks.isLocked(); }, kWaitMs));
  EXPECT_EQ(logins, 2);
  EXPECT_EQ(last_password, kPassword);
  EXPECT_EQ(session.state(), State::Online);
}

// 활동 신호: 30초 안의 입력을 버리지 않고 30초 되는 때 한 번 더 보낸다 — 서버의 유휴는 마지막으로 받은 신호부터 세므로, 버리면
// 서버가 클라이언트보다 최대 30초 먼저 잠근다. 가짜 시계로 입력 시각을 바꿔 가며 잰다.
TEST(ActivitySignal, ServerNeverLocksBeforeClient) {
  constexpr qint64 kEvery = 30'000, kIdle = 60'000;
  for (qint64 step = 1'000; step <= 59'000; step += 1'000) {
    std::optional<qint64> sent;      // 마지막으로 보낸 시각
    std::optional<qint64> pending;   // 나중에 보낼 시각
    qint64 last_input = 0, received = 0;
    int sends = 0;
    for (int i = 0; i < 7; ++i) {
      const qint64 now = i * step;
      if (pending && *pending <= now) {
        sent = received = *pending;
        pending.reset();
        ++sends;
      }
      last_input = now;
      const qint64 delay = LockManager::activityDelayMs(sent, now, kEvery);
      ASSERT_GE(delay, 0) << "버린 입력 " << now;
      ASSERT_LE(delay, kEvery);
      if (delay == 0) {
        sent = received = now;
        ++sends;
      } else if (!pending) {
        pending = now + delay;
      }
    }
    if (pending) received = *pending;
    EXPECT_GE(received + kIdle, last_input + kIdle) << step;  // 서버가 잠그는 시각 ≥ 클라이언트가 잠그는 시각
    EXPECT_LE(sends, 6 * step / kEvery + 1) << step;          // 30초에 한 번까지
  }
}

TEST_F(LockTest, LastInputWithinIntervalIsReportedLater) {
  LockManager locks(ctx());
  locks.setActivityEveryMs(600);
  QTest::keyClicks(outside, QStringLiteral("a"));
  const auto sent = [&] { return server.requests("POST", QStringLiteral("/api/v1/auth/activity")).size(); };
  ASSERT_TRUE(waitUntil([&] { return sent() == 1; }, kWaitMs));
  QTest::keyClicks(outside, QStringLiteral("bcd"));
  ASSERT_TRUE(waitUntil([&] { return sent() == 2; }, 3000));
  QTest::qWait(1500);
  EXPECT_EQ(sent(), 2);  // 입력이 없으면 더 보내지 않는다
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
  QElapsedTimer since_first;
  since_first.start();  // 첫 입력보다 앞에서 재므로 관리자가 잰 30초보다 늘 길다
  QTest::keyClicks(outside, QStringLiteral("abc"));
  ASSERT_TRUE(waitUntil([&] { return !server.requests("POST", QStringLiteral("/api/v1/auth/activity")).isEmpty(); }, kWaitMs));
  // 30초 안의 입력은 보내지 않는다 — 뒤에 보낸 확인용 요청이 도착할 때까지 activity 가 하나뿐이어야 한다
  QTest::keyClicks(outside, QStringLiteral("def"));
  const bool within = since_first.elapsed() < 30 * 1000;
  session.rest()->get(QStringLiteral("/api/v1/marker"), {});
  ASSERT_TRUE(waitUntil([&] { return !server.requests("GET", QStringLiteral("/api/v1/marker")).isEmpty(); }, kWaitMs));
  // 부하로 두 번째 입력이 30초 넘어 들어갔다면 두 번째 신호도 맞다 — 그때는 둘까지 본다
  const auto sent = server.requests("POST", QStringLiteral("/api/v1/auth/activity")).size();
  if (within)
    EXPECT_EQ(sent, 1);
  else
    EXPECT_LE(sent, 2);
}

TEST_F(LockTest, ScreenLockAlsoLocksServerSession) {
  LockManager locks(ctx());
  // 조작 잠금은 서버 세션을 잠그지 않는다(조회 · 영상이 계속 돌아야 한다) — 뒤에 보낸 확인용 요청까지 lock 이 없어야 한다
  locks.setControlLock(true);
  session.rest()->get(QStringLiteral("/api/v1/marker"), {});
  ASSERT_TRUE(waitUntil([&] { return !server.requests("GET", QStringLiteral("/api/v1/marker")).isEmpty(); }, kWaitMs));
  EXPECT_TRUE(server.requests("POST", QStringLiteral("/api/v1/auth/lock")).isEmpty());
  locks.lockScreen();
  ASSERT_TRUE(waitUntil([&] { return !server.requests("POST", QStringLiteral("/api/v1/auth/lock")).isEmpty(); }, kWaitMs));
  EXPECT_EQ(server.requests("POST", QStringLiteral("/api/v1/auth/lock"))[0].header("Authorization"), "Bearer tok");
}

TEST_F(LockTest, ForcedPasswordChangeCoversWindowAndSignsInAgain) {
  must_change = true;
  login(QStringLiteral("kim"));
  const int before = logins;
  LockManager locks(ctx());  // 첫 로그인의 loggedIn 안에서 만들어진 것처럼 — 뒤늦게라도 덮는다
  ASSERT_TRUE(waitUntil([&] { return locks.kind() == LockManager::Kind::Password; }, kWaitMs));
  QWidget* cover = locks.overlay();
  EXPECT_EQ(cover->objectName(), QStringLiteral("S0-change"));
  EXPECT_EQ(cover->geometry(), window.rect());
  auto* screen = child<LoginScreen>(cover, "S0");
  EXPECT_EQ(screen->property("mode").toString(), QStringLiteral("change"));
  EXPECT_TRUE(child<QLabel>(screen, "S0-05-user")->text().startsWith(QStringLiteral("kim · ")));
  EXPECT_TRUE(child(screen, "S0-05-old")->isVisible());  // 첫 로그인의 비밀번호는 모른다
  expectOutsideBlocked();
  // 잠금 단축키 · 의도는 변경 덮개를 바꾸지 않는다
  locks.lockScreen();
  locks.setControlLock(true);
  EXPECT_EQ(locks.kind(), LockManager::Kind::Password);

  // 옛 비밀번호 틀림 → 그 칸을 비우고 횟수 안내
  QTest::keyClicks(child(screen, "S0-05-old"), QStringLiteral("nope"));
  QTest::keyClicks(child(screen, "S0-05-new"), QStringLiteral("Xy9#kq2Lm4"));
  QTest::keyClicks(child(screen, "S0-05-confirm"), QStringLiteral("Xy9#kq2Lm4"));
  QTest::mouseClick(child(screen, "S0-05-submit"), Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return child(screen, "S0-05-error")->isVisible(); }, kWaitMs));
  EXPECT_EQ(child<QLabel>(screen, "S0-05-error")->text(), QStringLiteral("✕ 현재 비밀번호가 맞지 않습니다 (1/5)"));
  EXPECT_TRUE(child<QLineEdit>(screen, "S0-05-old")->text().isEmpty());
  EXPECT_EQ(locks.kind(), LockManager::Kind::Password);

  // 성공 → 덮개를 거두고 이 세션을 끝낸 뒤 새 비밀번호로 다시 로그인
  QTest::keyClicks(child(screen, "S0-05-old"), kPassword);
  QTest::keyClick(child(screen, "S0-05-confirm"), Qt::Key_Return);
  ASSERT_TRUE(waitUntil([&] { return !locks.isLocked(); }, kWaitMs));
  const auto changes = server.requests("POST", QStringLiteral("/api/v1/auth/password"));
  ASSERT_EQ(changes.size(), 2);
  EXPECT_EQ(changes.last().json().value("old_password", ""), kPassword.toStdString());
  EXPECT_EQ(changes.last().json().value("new_password", ""), "Xy9#kq2Lm4");
  EXPECT_EQ(changes.last().header("Authorization"), "Bearer tok");
  ASSERT_TRUE(waitUntil([&] { return logins == before + 1 && session.state() == State::Online; }, kWaitMs));
  EXPECT_EQ(server.requests("POST", QStringLiteral("/api/v1/auth/logout")).size(), 1);
  EXPECT_EQ(last_password, QStringLiteral("Xy9#kq2Lm4"));
  EXPECT_FALSE(locks.isLocked());  // 다시 로그인한 응답은 변경을 요구하지 않는다
  expectOutsideWorks();
}

// V3 · R8.5: 인증 구성의 금지 이름 계정(must_rename) — 주 창을 덮고 새 이름을 받는다(PUT /users/{자기 id}).
// 금지 · 있는 이름은 사유를 보이고, 바꾸면 이 세션을 끝내고 새 이름으로 다시 로그인한다(403 rename_required 로 못 받은 데이터를 새로).
TEST_F(LockTest, MustRenameCoversWindowAndSignsInWithNewName) {
  must_rename = true;
  login(QStringLiteral("admin"));
  const int before = logins;
  LockManager locks(ctx());
  ASSERT_TRUE(waitUntil([&] { return locks.kind() == LockManager::Kind::Rename; }, kWaitMs));
  QWidget* cover = locks.overlay();
  EXPECT_EQ(cover->objectName(), QStringLiteral("S0-rename"));
  EXPECT_EQ(cover->geometry(), window.rect());
  EXPECT_TRUE(child<QLabel>(cover, "S0-rename-note")->text().contains(QStringLiteral("admin")));
  EXPECT_TRUE(child(cover, "S0-rename-password")->isVisible());  // 첫 로그인의 비밀번호는 모른다
  expectOutsideBlocked();
  locks.lockScreen();  // 잠금보다 앞선다
  EXPECT_EQ(locks.kind(), LockManager::Kind::Rename);

  auto submit = [&](const QString& name) {
    auto* n = child<QLineEdit>(cover, "S0-rename-name");
    n->clear();
    QTest::keyClicks(n, name);
    QTest::mouseClick(child(cover, "S0-rename-submit"), Qt::LeftButton);
  };
  QPointer<QLineEdit> pw = child<QLineEdit>(cover, "S0-rename-password");
  QTest::keyClicks(pw, kPassword);
  // 금지 이름 · 있는 이름 → 사유, 덮개 그대로
  submit(QStringLiteral("root"));
  ASSERT_TRUE(waitUntil([&] { return child(cover, "S0-rename-error")->isVisible(); }, kWaitMs));
  EXPECT_TRUE(child<QLabel>(cover, "S0-rename-error")->text().contains(QStringLiteral("쓸 수 없는 이름"))) << child<QLabel>(cover, "S0-rename-error")->text().toStdString();
  submit(QStringLiteral("park"));
  ASSERT_TRUE(waitUntil([&] { return child<QLabel>(cover, "S0-rename-error")->text().contains(QStringLiteral("이미 있는")); }, kWaitMs));
  EXPECT_EQ(locks.kind(), LockManager::Kind::Rename);
  // 규칙에 맞지 않는 이름은 보내지 않는다(R8.5 — 영문자로 시작하는 3~32자)
  const auto sent = server.requests("PUT", QStringLiteral("/api/v1/users/u1")).size();
  submit(QStringLiteral("1x"));
  QTest::qWait(100);
  EXPECT_EQ(server.requests("PUT", QStringLiteral("/api/v1/users/u1")).size(), sent);

  // 성공 → 덮개를 거두고 세션을 끝낸 뒤 새 이름 · 입력한 비밀번호로 다시 로그인
  submit(QStringLiteral("kim.admin"));
  ASSERT_TRUE(waitUntil([&] { return logins == before + 1 && session.state() == State::Online; }, kWaitMs));
  const auto puts = server.requests("PUT", QStringLiteral("/api/v1/users/u1"));
  EXPECT_EQ(puts.last().json(), (json{{"username", "kim.admin"}}));  // 이름만 — 다른 칸은 보내지 않는다
  EXPECT_EQ(puts.last().header("Authorization"), "Bearer tok");
  EXPECT_EQ(server.requests("POST", QStringLiteral("/api/v1/auth/logout")).size(), 1);
  EXPECT_EQ(last_user, QStringLiteral("kim.admin"));
  EXPECT_EQ(last_password, kPassword);
  EXPECT_FALSE(locks.isLocked());
  EXPECT_TRUE(pw.isNull());  // 비밀번호 칸은 덮개와 함께 지워진다(입력이 남지 않는다)
  expectOutsideWorks();
}

// 이름을 바꿀 권한(user.manage)이 없으면 관리자에게 맡기라고 알리고, [다른 계정으로 로그인] 길만 둔다
TEST_F(LockTest, MustRenameWithoutPermissionTellsToAskAdmin) {
  server.route("PUT", "/api/v1/users/u1", [](const auto&) {
    return Response::json(403, {{"error", {{"code", "forbidden"}, {"message", "권한이 없다: user.manage"}}}});
  });
  must_rename = true;
  login(QStringLiteral("operator"));
  LockManager locks(ctx());
  ASSERT_TRUE(waitUntil([&] { return locks.kind() == LockManager::Kind::Rename; }, kWaitMs));
  QWidget* cover = locks.overlay();
  QTest::keyClicks(child<QLineEdit>(cover, "S0-rename-password"), kPassword);
  QTest::keyClicks(child<QLineEdit>(cover, "S0-rename-name"), QStringLiteral("op.kim"));
  QTest::mouseClick(child(cover, "S0-rename-submit"), Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return child(cover, "S0-rename-error")->isVisible(); }, kWaitMs));
  EXPECT_TRUE(child<QLabel>(cover, "S0-rename-error")->text().contains(QStringLiteral("관리자에게")));
  EXPECT_TRUE(child(cover, "S0-rename-switch")->isVisible());
  EXPECT_EQ(locks.kind(), LockManager::Kind::Rename);
}

TEST_F(LockTest, ExpiredPasswordCancelOnlyClosesCoverAndKeepsSession) {
  // 90일 만료 알림(password_expired · 강제 아님) — 마지막 변경 시각은 GET /me 의 password_changed_us
  constexpr qint64 kDay = 24LL * 3600 * 1'000'000;
  const qint64 changed = QDateTime::currentMSecsSinceEpoch() * 1000 - 94 * kDay - 60'000'000;
  server.route("GET", "/api/v1/me", [changed](const auto&) {
    return Response::json(200, {{"user", {{"id", "u1"}, {"username", "kim"}}}, {"password_changed_us", changed}});
  });
  expired = true;
  login(QStringLiteral("kim"));
  LockManager locks(ctx());
  ASSERT_TRUE(waitUntil([&] { return locks.kind() == LockManager::Kind::Password; }, kWaitMs));
  auto* screen = child<LoginScreen>(locks.overlay(), "S0");
  ASSERT_TRUE(waitUntil([&] { return child<QLabel>(screen, "S0-05-user")->text() == QStringLiteral("kim · 마지막 변경 94일 전"); },
                        kWaitMs))
      << child<QLabel>(screen, "S0-05-user")->text().toStdString();
  EXPECT_EQ(server.requests("GET", QStringLiteral("/api/v1/me"))[0].header("Authorization"), "Bearer tok");
  EXPECT_EQ(child(screen, "S0-05-cancel")->toolTip(), QStringLiteral("이번에는 바꾸지 않고 계속합니다(다음 로그인 때 다시 묻습니다)"));
  expectOutsideBlocked();
  // [취소] — 덮개만 거두고 세션은 그대로(로그아웃 · 로그인 대화 상자 없음)
  QTest::mouseClick(child(screen, "S0-05-cancel"), Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return !locks.isLocked(); }, kWaitMs));
  EXPECT_EQ(session.state(), State::Online);
  EXPECT_TRUE(server.requests("POST", QStringLiteral("/api/v1/auth/logout")).isEmpty());
  EXPECT_TRUE(window.findChildren<app::LoginDialog*>().isEmpty());
  expectOutsideWorks();
}

TEST_F(LockTest, PasswordChangeKnowsPasswordFromSignInAgainAndShowsReuse) {
  LockManager locks(ctx());
  locks.lockScreen();
  auto* lock_screen = child<LoginScreen>(locks.overlay(), "S0");
  QTest::mouseClick(child(lock_screen, "S0-06-switch"), Qt::LeftButton);
  QTest::mouseClick(child(lock_screen, "S0-06-logout"), Qt::LeftButton);
  auto* dialog = locks.overlay()->findChild<app::LoginDialog*>();
  ASSERT_TRUE(dialog);
  ASSERT_TRUE(waitUntil([&] { return dialog->isVisible(); }, kWaitMs));
  must_change = true;  // 관리자가 초기화한 계정
  QTest::keyClicks(child(dialog, "loginUser"), QStringLiteral("park"));
  QTest::keyClicks(child(dialog, "loginPassword"), kPassword);
  QTest::keyClick(child(dialog, "loginPassword"), Qt::Key_Return);
  ASSERT_TRUE(waitUntil([&] { return locks.kind() == LockManager::Kind::Password; }, kWaitMs));
  auto* screen = child<LoginScreen>(locks.overlay(), "S0");
  EXPECT_FALSE(child(screen, "S0-05-old")->isVisible());  // 방금 넣은 비밀번호를 쓴다(캔버스 모양 그대로)
  // 직전 비밀번호 재사용 → 서버 400 weak_password{reuse} → 규칙 줄에 ✕, 입력 유지
  QTest::keyClicks(child(screen, "S0-05-new"), kPassword);
  QTest::keyClicks(child(screen, "S0-05-confirm"), kPassword);
  ASSERT_TRUE(child(screen, "S0-05-submit")->isEnabled());
  QTest::mouseClick(child(screen, "S0-05-submit"), Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return loginState(screen) == QLatin1String("save_failed"); }, kWaitMs));
  EXPECT_TRUE(child(screen, "S0-05-rule-reuse")->isVisible());
  EXPECT_EQ(child<QLineEdit>(screen, "S0-05-confirm")->text(), kPassword);
  EXPECT_FALSE(child(screen, "S0-05-submit")->isEnabled());
  EXPECT_EQ(server.requests("POST", QStringLiteral("/api/v1/auth/password")).last().json().value("old_password", ""),
            kPassword.toStdString());

  // [취소] = toSignin — 강제 변경이라 세션을 끝내고 로그인 대화 상자로
  QTest::mouseClick(child(screen, "S0-05-cancel"), Qt::LeftButton);
  EXPECT_EQ(session.state(), State::LoggedOut);
  auto* again = locks.overlay()->findChild<app::LoginDialog*>();
  ASSERT_TRUE(again);
  ASSERT_TRUE(waitUntil([&] { return again->isVisible(); }, kWaitMs));
}
