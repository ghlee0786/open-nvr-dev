// 시동 자체시험(R21.7 · R21.8) — 판정표와 「거부면 로그인 화면에서 멈춤」.
#include <QFile>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include "app/startup_check.h"
#include "screens/login/login_rules.h"
#include "screens/login/login_screen.h"
#include "support/qt_test_util.h"
#include "ui/theme.h"

using namespace nvr::client;
using app::StartupCheck;
using app::judgeStartup;
using nvr::integrity::FileIssue;
using nvr::integrity::Profile;
using nvr::integrity::Report;
using nvr::integrity::Scope;
using R = StartupCheck::Result;

namespace {

Report report(bool signature_ok, std::vector<FileIssue> issues) {
  Report r;
  r.signature_ok = signature_ok;
  r.issues = std::move(issues);
  r.ok = signature_ok && r.issues.empty();
  if (!signature_ok) r.failures.push_back("서명이 맞지 않는다");
  for (const auto& i : r.issues) r.failures.push_back(i.kind + ": " + i.path);
  return r;
}

}  // namespace

TEST(StartupCheck, JudgesLikeServer) {
  const Report clean = report(true, {});
  const Report own = report(true, {{"nvr-client.exe", Scope::Own, "modified", "a", "b"}});
  const Report lgpl = report(true, {{"Qt6Core.dll", Scope::Lgpl, "modified", "a", "b"}});
  const Report bad_sig = report(false, {});

  EXPECT_EQ(judgeStartup(true, true, true, clean, Profile::Standard).result, R::Pass);
  EXPECT_EQ(judgeStartup(false, true, true, clean, Profile::Standard).result, R::Refuse);  // kc_init 실패
  EXPECT_EQ(judgeStartup(true, true, true, own, Profile::Standard).result, R::Refuse);
  EXPECT_EQ(judgeStartup(true, true, true, bad_sig, Profile::Standard).result, R::Refuse);
  const StartupCheck m = judgeStartup(true, true, true, lgpl, Profile::Standard);
  EXPECT_EQ(m.result, R::Modified);
  EXPECT_TRUE(m.message.contains(QStringLiteral("비평가 구성"))) << m.message.toStdString();
  EXPECT_TRUE(m.message.contains(QStringLiteral("Qt6Core.dll"))) << m.message.toStdString();
  EXPECT_EQ(judgeStartup(true, true, true, lgpl, Profile::Certified).result, R::Refuse);
  // 매니페스트 없음: 설치판은 거부 · 개발 판은 확인 안 됨으로 계속
  EXPECT_EQ(judgeStartup(true, false, true, {}, Profile::Standard).result, R::Refuse);
  EXPECT_EQ(judgeStartup(true, false, false, {}, Profile::Standard).result, R::Unverified);
  EXPECT_TRUE(judgeStartup(true, true, true, own, Profile::Standard).message.contains(QStringLiteral("nvr-client.exe")));
}

// 거부면 로그인 화면이 사유를 보이고 로그인하지 않는다 · 경고(비평가 구성)는 막지 않는다
TEST(StartupCheck, RefusedStartupBlocksSignIn) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  screens::login::LoginScreen s;
  s.setServers({QStringLiteral("https://nvr-a:7443")});
  s.setUser(QStringLiteral("kim"));
  s.findChild<QLineEdit*>(QStringLiteral("loginPassword"))->setText(QStringLiteral("pw"));
  s.show();
  QSignalSpy sign(&s, &screens::login::LoginScreen::signInRequested);
  auto* submit = s.findChild<QPushButton*>(QStringLiteral("loginSubmit"));
  ASSERT_NE(submit, nullptr);

  s.setStartupNotice(QStringLiteral("설치 파일이 변조되어 시작하지 않습니다: modified: nvr-client.exe"), true);
  EXPECT_FALSE(submit->isEnabled());
  EXPECT_TRUE(s.findChild<QWidget*>(QStringLiteral("S0-03"))->isVisible());
  QTest::keyClick(s.findChild<QWidget*>(QStringLiteral("loginPassword")), Qt::Key_Return);
  EXPECT_EQ(sign.count(), 0);

  s.setStartupNotice(QStringLiteral("⚠ 비평가 구성 — 바뀐 제3자 라이브러리: modified: Qt6Core.dll"), false);
  EXPECT_TRUE(submit->isEnabled());
  submit->click();
  EXPECT_EQ(sign.count(), 1);
}

// 기계 설정 파일의 최상위 profile(PRD 2913 · 설치 관리자) — 인증 구성 설치는 LGPL 만 바뀌어도 거부(리뷰 df9c F1)
TEST(StartupCheck, MachineProfileFileDrivesJudgement) {
  const QString dir = test::tempDataDir();
  const auto write = [&](const QByteArray& body) {
    const QString path = dir + QStringLiteral("/client-machine.json");
    QFile f(path);
    EXPECT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(body);
    return path;
  };
  const Report lgpl = report(true, {{"Qt6Core.dll", Scope::Lgpl, "modified", "a", "b"}});
  const auto certified = app::machineProfileFrom(write(R"({"profile":"certified","update":{"mode":"off"}})"));
  ASSERT_EQ(certified, Profile::Certified);
  EXPECT_EQ(judgeStartup(true, true, true, lgpl, *certified).result, R::Refuse);
  EXPECT_EQ(app::machineProfileFrom(write(R"({"profile":"standard"})")), Profile::Standard);
  EXPECT_EQ(app::machineProfileFrom(write(R"({"update":{"mode":"github"}})")), Profile::Standard);  // 없으면 standard
  EXPECT_EQ(app::machineProfileFrom(dir + QStringLiteral("/none.json")), Profile::Standard);
  EXPECT_EQ(app::machineProfileFrom(write(R"({"profile":"strict"})")), std::nullopt);  // 모르는 값 → 설정 오류
  EXPECT_EQ(app::machineProfileFrom(write(R"({"product":{"profile":"certified"}})")), Profile::Standard);  // 중첩 키는 보지 않는다
}

// 시동 거부 상태에서는 연결 불가 재시도 타이머가 돌아도 로그인하지 않는다(83e1 S0-01 과 함께 — 묶음 ④ 충돌 풀기)
TEST(StartupCheck, RefusedStartupNeverAutoRetries) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  screens::login::LoginScreen s;
  qint64 now = 1'000'000'000'000;
  s.setClock([&] { return now; });
  s.setServers({QStringLiteral("https://nvr-a:7443")});
  s.setUser(QStringLiteral("kim"));
  s.setPassword(QStringLiteral("pw"));
  QSignalSpy sign(&s, &screens::login::LoginScreen::signInRequested);
  s.setStartupNotice(QStringLiteral("설치 파일이 변조되어 시작하지 않습니다"), true);
  s.setFailure(screens::login::classifyFailure(0, QStringLiteral("network"), QStringLiteral("연결할 수 없다")));
  now += 60'000'000;
  s.setClock([&] { return now; });
  EXPECT_EQ(sign.count(), 0);
}
