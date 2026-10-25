// 와이어프레임 대조용 grab — NVR_GRAB_DIR 이 있을 때만 돈다(평소 ctest 에서는 건너뛴다).
//   S0(Login.dc.html) 상태 보기 5가지 · S1-18(Main.dc.html '조작 잠금' 닫힘 · 열림)을 가짜 데이터로 1440×900 에 띄워 PNG 로 남긴다.
//   offscreen 은 글꼴 폴더를 따로 받아야 한글이 나온다: QT_QPA_FONTDIR=C:\Windows\Fonts NVR_GRAB_DIR=<폴더> ctest -R LoginGrab
//   그다음 scripts/e2e-compare.ps1 -Board S0 -State "로그인 실패"(상태 보기 이름) -Client <png> 로 캔버스와 나란히 본다.
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QPushButton>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/paths.h"
#include "net/session_manager.h"
#include "screens/login/lock_manager.h"
#include "screens/login/login_rules.h"
#include "screens/login/login_screen.h"
#include "screens/screen_host.h"
#include "support/qt_test_util.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::login;

namespace {

constexpr QSize kBoard(1440, 900);

QString grabDir() { return qEnvironmentVariable("NVR_GRAB_DIR"); }

// 보이기 · 숨기기 뒤 레이아웃 요청은 한 단계씩 부모로 올라간다 — 더 올라올 것이 없을 때까지 돌린다
void flushLayouts() {
  for (int i = 0; i < 16; ++i) {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    QApplication::processEvents();
  }
}

void save(QWidget* w, const QString& name) {
  flushLayouts();
  ASSERT_TRUE(w->grab().save(QDir(grabDir()).filePath(name))) << name.toStdString();
}

void writeNodes() {
  QFile f(appDataDir() + QStringLiteral("/nodes.json"));
  ASSERT_TRUE(f.open(QIODevice::WriteOnly));
  f.write(R"({"nodes":[{"id":"NODE-A","url":"https://nvr-a.site.local:7443","role":"active"},)"
          R"({"id":"NODE-B","url":"https://nvr-b.site.local:7443","role":"standby"}]})");
}

// 캔버스와 같은 값(kim.operator · 12자 비밀번호)
void fill(LoginScreen& s) {
  s.setServers({QStringLiteral("https://nvr-a.site.local:7443"), QStringLiteral("https://nvr-b.site.local:7443")});
  s.setUser(QStringLiteral("kim.operator"));
  s.findChild<QLineEdit*>(QStringLiteral("loginPassword"))->setText(QStringLiteral("xxxxxxxxxxxx"));
}

}  // namespace

TEST(LoginGrab, Board) {
  if (grabDir().isEmpty()) GTEST_SKIP() << "NVR_GRAB_DIR 이 없다";
  QDir().mkpath(grabDir());
  test::tempDataDir();
  writeNodes();
  const qint64 now = QDateTime::fromString(QStringLiteral("2026-10-23T14:32:48"), Qt::ISODate).toMSecsSinceEpoch() * 1000;
  for (ui::Theme theme : {ui::Theme::Dark, ui::Theme::Light}) {
    ui::ThemeManager::instance().setTheme(theme);
    const QString th = ui::themeId(theme);
    {
      LoginScreen s;
      s.resize(kBoard);
      s.setClock([now] { return now; });
      fill(s);
      s.show();
      ASSERT_TRUE(QTest::qWaitForWindowExposed(&s, 30000));
      save(&s, QStringLiteral("S0-idle-%1.png").arg(th));
      LoginFailure bad;
      bad.kind = LoginFailure::Kind::BadCredentials;
      bad.remaining = 2;
      s.setFailure(bad);
      save(&s, QStringLiteral("S0-fail-%1.png").arg(th));
      LoginFailure locked;
      locked.kind = LoginFailure::Kind::Locked;
      locked.locked_until_us = now + 552'000'000;
      s.setFailure(locked);
      save(&s, QStringLiteral("S0-locked-%1.png").arg(th));
    }
    {
      LoginScreen s;
      s.resize(kBoard);
      s.setMode(LoginScreen::Mode::Lock);
      s.setLockInfo(QStringLiteral("kim.operator"), now - 30 * 60 * 1'000'000LL);
      s.show();
      ASSERT_TRUE(QTest::qWaitForWindowExposed(&s, 30000));
      save(&s, QStringLiteral("S0-screen-%1.png").arg(th));
      QTest::mouseClick(s.findChild<QPushButton*>(QStringLiteral("S0-06-switch")), Qt::LeftButton);
      save(&s, QStringLiteral("S0-screen-ask-%1.png").arg(th));
    }
    {
      // S0-05 — 캔버스처럼 규칙 두 줄은 맞고 두 칸이 다르다
      LoginScreen s;
      s.resize(kBoard);
      s.setMode(LoginScreen::Mode::Change);
      s.setChangeInfo(QStringLiteral("kim.operator"), QStringLiteral("마지막 변경 94일 전"), false);
      s.findChild<QLineEdit*>(QStringLiteral("S0-05-new"))->setText(QStringLiteral("Xy9#kq2Lm4"));
      s.findChild<QLineEdit*>(QStringLiteral("S0-05-confirm"))->setText(QStringLiteral("Xy9#kq2Lm5"));
      s.show();
      ASSERT_TRUE(QTest::qWaitForWindowExposed(&s, 30000));
      save(&s, QStringLiteral("S0-change-%1.png").arg(th));
    }
    {
      // S1-18 — 빈 주 창 위 조작 잠금 덮개(서버 없이: 해제는 누르지 않는다)
      net::SessionManager session;
      ui::MainWindow window;
      actions::ActionRegistry registry;
      actions::registerDefaults(registry);
      screens::ScreenHost host{&window, &registry};
      screens::ScreenContext ctx;
      ctx.session = &session;
      ctx.actions = &registry;
      ctx.window = &window;
      ctx.host = &host;
      window.resize(kBoard);
      window.show();
      ASSERT_TRUE(QTest::qWaitForWindowExposed(&window, 30000));
      LockManager locks(ctx);
      locks.setControlLock(true);
      save(&window, QStringLiteral("S1-18-closed-%1.png").arg(th));
      locks.setControlLock(false);  // 해제 칸 열기
      save(&window, QStringLiteral("S1-18-open-%1.png").arg(th));
    }
  }
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}
