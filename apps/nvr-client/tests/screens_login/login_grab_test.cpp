// 와이어프레임 대조용 grab — NVR_GRAB_DIR 이 있을 때만 PNG 를 남기고, 평소 ctest 에서도 캔버스와 맞춰 볼 수 있는
//   요소(카드 400 · 가운데 · pn/bg 색 · 캔버스 글)는 가른다.
//   S0(Login.dc.html) 상태 보기 5가지 · S1-18(Main.dc.html '조작 잠금' 닫힘 · 열림)을 가짜 데이터로 1440×900 에 띄워 PNG 로 남긴다.
//   offscreen 은 글꼴 폴더를 따로 받아야 한글이 나온다: QT_QPA_FONTDIR=C:\Windows\Fonts NVR_GRAB_DIR=<폴더> ctest -R LoginGrab
//   그다음 scripts/e2e-compare.ps1 -Board S0 -State "로그인 실패"(상태 보기 이름) -Client <png> 로 캔버스와 나란히 본다.
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QLabel>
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
  if (grabDir().isEmpty()) return;  // 평소 ctest — 그림은 남기지 않고 아래 대조만 한다
  ASSERT_TRUE(w->grab().save(QDir(grabDir()).filePath(name))) << name.toStdString();
}

// 캔버스와 맞춰 볼 수 있는 것은 그림만 남기지 않고 함께 가른다 — 카드 크기 · 자리(400 · 가운데), 카드 · 바탕 색 토큰
void expectCard(QWidget* s) {
  flushLayouts();
  QWidget* card = s->findChild<QWidget*>(QStringLiteral("loginCard"));
  ASSERT_TRUE(card);
  EXPECT_EQ(card->width(), 400);
  EXPECT_EQ(card->x(), (kBoard.width() - 400) / 2);
  const QImage img = s->grab().toImage();
  const auto& tm = ui::ThemeManager::instance();
  EXPECT_EQ(img.pixelColor(card->x() + 40, card->y() + 6).rgb(), tm.color(u"pn").rgb()) << "카드 바탕 pn";
  EXPECT_EQ(img.pixelColor(4, kBoard.height() - 4).rgb(), tm.color(u"bg").rgb()) << "바탕 bg";
}

QString text(QWidget* root, const char* name) {
  auto* l = root->findChild<QLabel*>(QString::fromLatin1(name));
  return l && l->isVisibleTo(root) ? l->text() : QString();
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
  if (!grabDir().isEmpty()) QDir().mkpath(grabDir());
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
      s.focusFirst();  // 제품처럼 첫 입력 칸에 포커스(아니면 테마 버튼에 포커스 테두리가 그려진다)
      save(&s, QStringLiteral("S0-idle-%1.png").arg(th));
      expectCard(&s);
      EXPECT_EQ(text(&s, "S0-01-nodes").count(QStringLiteral("●")), 2);  // Active · Standby 두 노드
      LoginFailure bad;
      bad.kind = LoginFailure::Kind::BadCredentials;
      bad.remaining = 2;
      s.setFailure(bad);
      save(&s, QStringLiteral("S0-fail-%1.png").arg(th));
      expectCard(&s);
      EXPECT_EQ(text(&s, "S0-03"), QStringLiteral("✕ 비밀번호가 맞지 않습니다 (3/5)"));  // 캔버스 글
      LoginFailure locked;
      locked.kind = LoginFailure::Kind::Locked;
      locked.locked_until_us = now + 552'000'000;
      s.setFailure(locked);
      save(&s, QStringLiteral("S0-locked-%1.png").arg(th));
      expectCard(&s);
      EXPECT_TRUE(text(&s, "S0-03-until").endsWith(QStringLiteral("에 풀림 · 남은 9:12")));  // 캔버스 "14:42 에 풀림 · 남은 9:12"
      EXPECT_FALSE(s.findChild<QPushButton*>(QStringLiteral("loginSubmit"))->isEnabled());
    }
    {
      LoginScreen s;
      s.resize(kBoard);
      s.setMode(LoginScreen::Mode::Lock);
      s.setLockInfo(QStringLiteral("kim.operator"), now - 30 * 60 * 1'000'000LL);
      s.show();
      ASSERT_TRUE(QTest::qWaitForWindowExposed(&s, 30000));
      s.focusFirst();  // 제품처럼 첫 입력 칸에 포커스(아니면 테마 버튼에 포커스 테두리가 그려진다)
      save(&s, QStringLiteral("S0-screen-%1.png").arg(th));
      expectCard(&s);
      EXPECT_EQ(text(&s, "S0-06-user"), QStringLiteral("kim.operator · 14:02 부터"));  // 캔버스 글
      QTest::mouseClick(s.findChild<QPushButton*>(QStringLiteral("S0-06-switch")), Qt::LeftButton);
      save(&s, QStringLiteral("S0-screen-ask-%1.png").arg(th));
    }
    {
      // S0-05 — 캔버스처럼 규칙 두 줄은 맞고 두 칸이 다르다. 사용자 줄은 제품이 만드는 글(changeNote — 마지막 변경 94일 전)
      LoginScreen s;
      s.resize(kBoard);
      s.setMode(LoginScreen::Mode::Change);
      s.setChangeInfo(QStringLiteral("kim.operator"), changeNote(false, now - 94LL * 24 * 3600 * 1'000'000, now), false,
                      false);
      s.findChild<QLineEdit*>(QStringLiteral("S0-05-new"))->setText(QStringLiteral("Xy9#kq2Lm4"));
      s.findChild<QLineEdit*>(QStringLiteral("S0-05-confirm"))->setText(QStringLiteral("Xy9#kq2Lm5"));
      s.show();
      ASSERT_TRUE(QTest::qWaitForWindowExposed(&s, 30000));
      s.focusFirst();  // 제품처럼 첫 입력 칸에 포커스(아니면 테마 버튼에 포커스 테두리가 그려진다)
      save(&s, QStringLiteral("S0-change-%1.png").arg(th));
      expectCard(&s);
      EXPECT_EQ(text(&s, "S0-05-user"), QStringLiteral("kim.operator · 마지막 변경 94일 전"));
      EXPECT_EQ(text(&s, "S0-05-rule-length"), QStringLiteral("✓ 9자 이상"));
      EXPECT_EQ(text(&s, "S0-05-rule-match"), QStringLiteral("✕ 두 칸이 같지 않음"));
      // 캔버스는 세 줄만 — 어긴 규칙(반복 · 연속 · ID · 재사용)은 줄이 없다
      for (const char* id : {"S0-05-rule-user_id", "S0-05-rule-repeat", "S0-05-rule-sequence", "S0-05-rule-reuse"})
        EXPECT_TRUE(text(&s, id).isEmpty()) << id;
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
