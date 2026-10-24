// src/ui 테마(계약 4) 시험 — 토큰 표 · QPalette · QSS · 실행 중 전환 · client.ini 저장/복원
#include <QApplication>
#include <QSettings>
#include <QSignalSpy>
#include <QStyle>
#include <gtest/gtest.h>

#include "support/qt_test_util.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::ui;

namespace {

struct Expected {
  const char* name;
  const char* dark;
  const char* light;
};

// 요청의 토큰 표(+ vid) — 구현의 표와 따로 적어 둔다.
const Expected kExpected[] = {
    {"bg", "#0B0E12", "#EDF0F4"},  {"ch", "#080A0D", "#FFFFFF"},  {"pn", "#12161C", "#FFFFFF"},
    {"tb", "#161B22", "#F6F8FA"},  {"rs", "#1C2530", "#EEF2F6"},  {"ln", "#232A34", "#DDE3E9"},
    {"ln2", "#2C3440", "#CBD3DB"}, {"ln3", "#34404F", "#B4BEC9"}, {"tx", "#E7EBF0", "#15202B"},
    {"tx2", "#C5CDD8", "#34424F"}, {"tx3", "#A3ADBA", "#55626F"}, {"tx4", "#7D8796", "#66727F"},
    {"ac", "#4D9BFF", "#1F6FE0"},  {"acb", "#1E3A5F", "#DCE9FB"}, {"act", "#FFFFFF", "#0B3D91"},
    {"sel", "#1B2533", "#E6EFFC"}, {"rec", "#FF5B52", "#D93A32"}, {"ev", "#FFA53D", "#E08A1E"},
    {"evt", "#FFC27A", "#9A5800"}, {"ok", "#36D399", "#1E9E63"},  {"okt", "#8CF0C4", "#12704A"},
    {"pu", "#B48CFF", "#7C4DDB"},  {"vid", "#080A0D", "#080A0D"},
};

QColor hex(const char* s) { return QColor(QString::fromLatin1(s)); }

class ThemeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ThemeManager::instance().setTheme(Theme::Dark);
  }
};

}  // namespace

TEST(ThemeTokens, AllValuesMatchTable) {
  QStringList names;
  for (const auto& e : kExpected) {
    names << QString::fromLatin1(e.name);
    EXPECT_EQ(themeColor(Theme::Dark, QString::fromLatin1(e.name)), hex(e.dark)) << e.name;
    EXPECT_EQ(themeColor(Theme::Light, QString::fromLatin1(e.name)), hex(e.light)) << e.name;
  }
  EXPECT_EQ(themeTokenNames(), names);
  EXPECT_FALSE(themeColor(Theme::Dark, u"nope").isValid());
  // 영상 영역은 두 테마 모두 어둡다
  EXPECT_LT(themeColor(Theme::Light, u"vid").lightness(), 32);
}

TEST(ThemeTokens, PaletteRoles) {
  for (Theme t : {Theme::Dark, Theme::Light}) {
    const QPalette p = themePalette(t);
    auto c = [t](const char* token) { return themeColor(t, QString::fromLatin1(token)); };
    EXPECT_EQ(p.color(QPalette::Active, QPalette::Window), c("bg"));
    EXPECT_EQ(p.color(QPalette::Active, QPalette::Base), c("pn"));
    EXPECT_EQ(p.color(QPalette::Active, QPalette::AlternateBase), c("rs"));
    EXPECT_EQ(p.color(QPalette::Active, QPalette::Text), c("tx"));
    EXPECT_EQ(p.color(QPalette::Active, QPalette::WindowText), c("tx"));
    EXPECT_EQ(p.color(QPalette::Active, QPalette::PlaceholderText), c("tx4"));
    EXPECT_EQ(p.color(QPalette::Active, QPalette::Button), c("tb"));
    EXPECT_EQ(p.color(QPalette::Active, QPalette::ButtonText), c("tx2"));
    EXPECT_EQ(p.color(QPalette::Active, QPalette::Highlight), c("ac"));
    EXPECT_EQ(p.color(QPalette::Active, QPalette::HighlightedText), c("act"));
    EXPECT_EQ(p.color(QPalette::Active, QPalette::ToolTipBase), c("tb"));
    EXPECT_EQ(p.color(QPalette::Disabled, QPalette::Text), c("tx4"));
    EXPECT_EQ(p.color(QPalette::Disabled, QPalette::WindowText), c("tx4"));
    EXPECT_EQ(p.color(QPalette::Disabled, QPalette::ButtonText), c("tx4"));
  }
}

TEST(ThemeTokens, ApplyTokensUsesLongestName) {
  EXPECT_EQ(applyThemeTokens(QStringLiteral("a{b:@ln2;c:@ln;d:@acb;e:@ac;f:@zz}"), Theme::Dark),
            QStringLiteral("a{b:#2C3440;c:#232A34;d:#1E3A5F;e:#4D9BFF;f:@zz}"));
}

TEST(ThemeTokens, StyleSheetHasTokenColors) {
  for (Theme t : {Theme::Dark, Theme::Light}) {
    const QString qss = themeStyleSheet(t);
    EXPECT_FALSE(qss.contains(QLatin1Char('@')));
    for (const char* token : {"bg", "pn", "tb", "rs", "ln", "ln2", "ln3", "tx", "tx2", "tx3", "tx4", "ac", "acb", "act", "sel"})
      EXPECT_TRUE(qss.contains(themeColor(t, QString::fromLatin1(token)).name(), Qt::CaseInsensitive)) << token;
    for (const char* sel : {"QMainWindow", "QDockWidget::title", "QStatusBar", "QToolButton", "QPushButton", "QLineEdit",
                            "QMenu", "QScrollBar", "QTabBar"})
      EXPECT_TRUE(qss.contains(QLatin1StringView(sel))) << sel;
  }
}

TEST_F(ThemeTest, SetThemeAppliesImmediately) {
  auto& tm = ThemeManager::instance();
  {
    // 앱 QSS 가 있으면 style() 이 QStyleSheetStyle 감싸개라 이름이 비므로 잠시 QSS 를 떼고 바탕 스타일을 본다.
    const QString qss = qApp->styleSheet();
    qApp->setStyleSheet({});
    EXPECT_EQ(qApp->style()->name().toLower(), QStringLiteral("fusion"));
    qApp->setStyleSheet(qss);
  }
  QSignalSpy spy(&tm, &ThemeManager::themeChanged);

  tm.setTheme(Theme::Light);
  ASSERT_EQ(spy.count(), 1);
  EXPECT_EQ(spy.at(0).at(0).value<Theme>(), Theme::Light);
  EXPECT_EQ(tm.theme(), Theme::Light);
  EXPECT_EQ(qApp->palette().color(QPalette::Window), hex("#EDF0F4"));
  EXPECT_EQ(qApp->palette().color(QPalette::Highlight), hex("#1F6FE0"));
  EXPECT_EQ(qApp->styleSheet(), themeStyleSheet(Theme::Light));
  EXPECT_EQ(tm.color(u"bg"), hex("#EDF0F4"));

  tm.setTheme(Theme::Light);  // 같은 테마 — 신호 없음
  EXPECT_EQ(spy.count(), 1);

  tm.toggle();
  EXPECT_EQ(spy.count(), 2);
  EXPECT_EQ(tm.theme(), Theme::Dark);
  EXPECT_EQ(qApp->palette().color(QPalette::Window), hex("#0B0E12"));
  EXPECT_EQ(qApp->styleSheet(), themeStyleSheet(Theme::Dark));
}

TEST_F(ThemeTest, SavedToClientIniAndRestored) {
  const QString dir = test::tempDataDir();
  const QString ini = dir + QStringLiteral("/client.ini");
  auto& tm = ThemeManager::instance();
  tm.setTheme(Theme::Light);
  EXPECT_EQ(QSettings(ini, QSettings::IniFormat).value("ui/theme").toString(), QStringLiteral("light"));
  tm.setTheme(Theme::Dark);
  EXPECT_EQ(QSettings(ini, QSettings::IniFormat).value("ui/theme").toString(), QStringLiteral("dark"));

  // 다음 실행 — 저장된 값으로 복원
  QSettings(ini, QSettings::IniFormat).setValue("ui/theme", "light");
  QSignalSpy spy(&tm, &ThemeManager::themeChanged);
  tm.restore();
  EXPECT_EQ(tm.theme(), Theme::Light);
  EXPECT_EQ(spy.count(), 1);
  EXPECT_EQ(qApp->palette().color(QPalette::Window), hex("#EDF0F4"));

  // 저장 값이 없으면 다크
  test::tempDataDir();
  tm.restore();
  EXPECT_EQ(tm.theme(), Theme::Dark);
}
