// src/ui 테마(계약 4 · 디자인 시스템) 시험 — 토큰 표 · 대비 · 영상 고정색 · QPalette · QSS · 글꼴 · 아이콘 · 포커스 링 ·
// 실행 중 전환 · client.ini 저장/복원
#include <cmath>

#include <QApplication>
#include <QDirIterator>
#include <QFile>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalSpy>
#include <QStyle>
#include <QTest>
#include <QVBoxLayout>
#include <gtest/gtest.h>

#include "support/qt_test_util.h"
#include "ui/focus_ring.h"
#include "ui/icons.h"
#include "ui/metrics.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::ui;

namespace {

struct Expected {
  const char* name;
  const char* dark;
  const char* light;
};

// 디자인 시스템 2.1 의 테마 토큰 표 — 구현의 표와 따로 적어 둔다.
const Expected kExpected[] = {
    {"bg", "#0B0E12", "#EDF0F4"},     {"ch", "#080A0D", "#FFFFFF"},     {"pn", "#12161C", "#FFFFFF"},
    {"tb", "#161B22", "#F6F8FA"},     {"rs", "#1C2530", "#EEF2F6"},     {"sel", "#1B2533", "#E6EFFC"},
    {"acb", "#1E3A5F", "#DCE9FB"},    {"ln", "#232A34", "#DDE3E9"},     {"ln2", "#2C3440", "#CBD3DB"},
    {"ln3", "#5E6A7B", "#808B97"},    {"tx", "#E7EBF0", "#15202B"},     {"tx2", "#C5CDD8", "#34424F"},
    {"tx3", "#A3ADBA", "#55626F"},    {"tx4", "#87919F", "#5F6B78"},    {"ac", "#4D9BFF", "#1A66D1"},
    {"act", "#FFFFFF", "#0B3D91"},    {"inv", "#08111E", "#FFFFFF"},    {"rec", "#FF5B52", "#D93A32"},
    {"rect", "#FF8A82", "#C0362F"},   {"ev", "#FFA53D", "#BD7010"},     {"evt", "#FFC27A", "#9A5800"},
    {"ok", "#36D399", "#1A8F59"},     {"okt", "#8CF0C4", "#12704A"},    {"pu", "#B48CFF", "#7C4DDB"},
    {"okb", "#123326", "#E3F6EC"},    {"wb", "#2B2010", "#FFF4E0"},     {"bb", "#2A1515", "#FDECEC"},
    {"wl", "#7A5320", "#E9B66B"},     {"bl", "#6A2E2E", "#EBA3A0"},     {"lane", "#4A7DB8", "#2F6BC4"},
    {"laneev", "#E8912D", "#C2661C"}, {"hatch1", "#161B22", "#EEF2F6"}, {"hatch2", "#1C222B", "#DDE3E9"},
    {"sh", "#8C000000", "#2E101828"},
};

// 2.4 영상 고정색
const std::pair<const char*, const char*> kVideoExpected[] = {
    {"vbg", "#0E1218"},  {"vov", "#D1080B0F"}, {"vtx", "#E7EBF0"},   {"vtx2", "#C5CDD8"}, {"vtx3", "#A3ADBA"},
    {"vrec", "#FF8A82"}, {"vev", "#FFC27A"},   {"vok", "#8CF0C4"},   {"vac", "#4D9BFF"},  {"vact", "#A9CDFF"},
    {"vrecl", "#FF5B52"}, {"vevl", "#FFA53D"}, {"vbl", "#B04842"},   {"vwl", "#8A6A2E"},
};

QColor hex(const char* s) { return QColor(QString::fromLatin1(s)); }

// WCAG 2.x 상대 휘도 · 대비
double luminance(const QColor& c) {
  auto lin = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
  return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
}
double contrast(const QColor& a, const QColor& b) {
  const double la = luminance(a), lb = luminance(b);
  return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}
// 반투명 색을 바탕 위에 합성
QColor over(const QColor& fg, const QColor& bg) {
  const double a = fg.alphaF();
  return QColor::fromRgbF(static_cast<float>(fg.redF() * a + bg.redF() * (1 - a)),
                          static_cast<float>(fg.greenF() * a + bg.greenF() * (1 - a)),
                          static_cast<float>(fg.blueF() * a + bg.blueF() * (1 - a)));
}

bool near(const QColor& a, const QColor& b) {
  return std::abs(a.red() - b.red()) <= 1 && std::abs(a.green() - b.green()) <= 1 && std::abs(a.blue() - b.blue()) <= 1;
}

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
  EXPECT_FALSE(themeColor(Theme::Dark, u"vid").isValid());  // 영상 색은 테마 표에 없다
}

// 기준이 있는 쌍(글자 4.5 · 비글자 3) × 두 테마 = 72검사가 모두 통과해야 한다.
TEST(ThemeTokens, ContrastPairsMeetWcag) {
  struct Pair {
    const char *fg, *bg;
    double min;
  };
  const Pair pairs[] = {
      {"tx", "bg", 4.5},   {"tx", "pn", 4.5},   {"tx2", "pn", 4.5},  {"tx2", "sel", 4.5}, {"tx3", "pn", 4.5},
      {"tx3", "bg", 4.5},  {"tx3", "rs", 4.5},  {"tx4", "pn", 4.5},  {"tx4", "bg", 4.5},  {"tx4", "tb", 4.5},
      {"tx4", "rs", 4.5},  {"tx4", "sel", 4.5}, {"ac", "pn", 4.5},   {"ac", "bg", 4.5},   {"act", "acb", 4.5},
      {"inv", "ac", 4.5},  {"inv", "rec", 4.5}, {"rect", "pn", 4.5}, {"rect", "bb", 4.5}, {"evt", "pn", 4.5},
      {"evt", "wb", 4.5},  {"okt", "pn", 4.5},  {"okt", "okb", 4.5}, {"pu", "pn", 4.5},   {"ln3", "pn", 3},
      {"ln3", "bg", 3},    {"ln3", "tb", 3},    {"ac", "acb", 3},    {"ac", "sel", 3},    {"rec", "pn", 3},
      {"rec", "bg", 3},    {"ev", "pn", 3},     {"ev", "bg", 3},     {"ok", "pn", 3},     {"ok", "bg", 3},
      {"lane", "rs", 3},
  };
  int checks = 0;
  for (Theme t : {Theme::Dark, Theme::Light})
    for (const auto& p : pairs) {
      const double r = contrast(themeColor(t, QString::fromLatin1(p.fg)), themeColor(t, QString::fromLatin1(p.bg)));
      EXPECT_GE(r, p.min) << themeId(t).toStdString() << ' ' << p.fg << '/' << p.bg << " = " << r;
      ++checks;
    }
  EXPECT_EQ(checks, 72);
  // 바뀐 값의 근거가 된 수치(문서 2.3) 두 개를 그대로 확인 — 계산식이 문서와 같다.
  EXPECT_NEAR(contrast(themeColor(Theme::Dark, u"ln3"), themeColor(Theme::Dark, u"pn")), 3.30, 0.01);
  EXPECT_NEAR(contrast(themeColor(Theme::Light, u"ac"), themeColor(Theme::Light, u"bg")), 4.75, 0.01);
  EXPECT_GE(contrast(themeColor(Theme::Light, u"laneev"), themeColor(Theme::Light, u"rs")), 3.0);
}

TEST(ThemeTokens, VideoColorsAndContrastOnWhiteVideo) {
  QStringList names;
  for (const auto& [name, value] : kVideoExpected) {
    names << QString::fromLatin1(name);
    EXPECT_EQ(videoColor(QString::fromLatin1(name)), hex(value)) << name;
  }
  EXPECT_EQ(videoTokenNames(), names);
  EXPECT_FALSE(videoColor(u"bg").isValid());

  // 최악(흰 영상) 위에 vov 를 깐 바탕에서 영상 위 글자 4.5 이상
  const QColor backdrop = over(videoColor(u"vov"), QColor(Qt::white));
  EXPECT_TRUE(near(backdrop, hex("#34373A"))) << backdrop.name().toStdString();
  for (const char* token : {"vtx", "vtx2", "vtx3", "vrec", "vev", "vok", "vact"})
    EXPECT_GE(contrast(videoColor(QString::fromLatin1(token)), backdrop), 4.5) << token;
  // 테두리는 어두운 영상 위에서 3 이상
  for (const char* token : {"vbl", "vwl", "vac", "vevl", "vrecl"})
    EXPECT_GE(contrast(videoColor(QString::fromLatin1(token)), hex("#10161D")), 3.0) << token;
}

TEST(ThemeTokens, PaletteRoles) {
  for (Theme t : {Theme::Dark, Theme::Light}) {
    const QPalette p = themePalette(t);
    auto c = [t](const char* token) { return themeColor(t, QString::fromLatin1(token)); };
    for (auto group : {QPalette::Active, QPalette::Inactive}) {  // Active = Inactive
      EXPECT_EQ(p.color(group, QPalette::Window), c("bg"));
      EXPECT_EQ(p.color(group, QPalette::WindowText), c("tx"));
      EXPECT_EQ(p.color(group, QPalette::Text), c("tx"));
      EXPECT_EQ(p.color(group, QPalette::ButtonText), c("tx"));
      EXPECT_EQ(p.color(group, QPalette::Base), c("pn"));
      EXPECT_EQ(p.color(group, QPalette::AlternateBase), c("tb"));
      EXPECT_EQ(p.color(group, QPalette::Button), c("pn"));
      EXPECT_EQ(p.color(group, QPalette::ToolTipBase), c("rs"));
      EXPECT_EQ(p.color(group, QPalette::ToolTipText), c("tx"));
      EXPECT_EQ(p.color(group, QPalette::PlaceholderText), c("tx4"));
      EXPECT_EQ(p.color(group, QPalette::Highlight), c("ac"));
      EXPECT_EQ(p.color(group, QPalette::HighlightedText), c("inv"));
      EXPECT_EQ(p.color(group, QPalette::Accent), c("ac"));
      EXPECT_EQ(p.color(group, QPalette::Link), c("ac"));
      EXPECT_EQ(p.color(group, QPalette::LinkVisited), c("ac"));
      EXPECT_EQ(p.color(group, QPalette::BrightText), c("rect"));
      EXPECT_EQ(p.color(group, QPalette::Light), c("tb"));
      EXPECT_EQ(p.color(group, QPalette::Midlight), c("rs"));
      EXPECT_EQ(p.color(group, QPalette::Mid), c("ln2"));
      EXPECT_EQ(p.color(group, QPalette::Dark), c("ln3"));
      EXPECT_EQ(p.color(group, QPalette::Shadow), c("ch"));
    }
    // 비활성 글자 = tx 를 pn 위 45% 로 섞은 값(문서 표: 다크 #72767B · 라이트 #969BA0)
    const QColor disabled = hex(t == Theme::Dark ? "#72767B" : "#969BA0");
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
      EXPECT_TRUE(near(p.color(QPalette::Disabled, role), disabled)) << p.color(QPalette::Disabled, role).name().toStdString();
    EXPECT_EQ(themeColor(t, u"txd"), p.color(QPalette::Disabled, QPalette::Text));
    EXPECT_EQ(p.color(QPalette::Disabled, QPalette::Base), c("rs"));
    EXPECT_EQ(p.color(QPalette::Disabled, QPalette::Button), c("rs"));
  }
}

TEST(ThemeTokens, ApplyTokensColorsAndMetrics) {
  EXPECT_EQ(applyThemeTokens(QStringLiteral("a{b:{{ln2}};c:{{ln}};d:{{acb}};e:{{ac}};f:{{zz}};g:{{r-md}};h:{{h-ctl}}}"),
                             Theme::Dark),
            QStringLiteral("a{b:#2c3440;c:#232a34;d:#1e3a5f;e:#4d9bff;f:{{zz}};g:6px;h:26px}"));
  // 반투명 토큰은 rgba()
  EXPECT_EQ(applyThemeTokens(QStringLiteral("{{sh}}"), Theme::Dark), QStringLiteral("rgba(0, 0, 0, 0.55)"));
}

TEST(ThemeTokens, StyleSheetHasTokenColorsAndVariants) {
  for (Theme t : {Theme::Dark, Theme::Light}) {
    const QString qss = themeStyleSheet(t);
    EXPECT_FALSE(qss.contains(QStringLiteral("{{"))) << "치환되지 않은 이름";
    // tx4(자리표시 글자)는 팔레트 PlaceholderText 로 준다
    for (const char* token : {"bg", "ch", "pn", "tb", "rs", "ln", "ln2", "ln3", "tx", "tx2", "tx3", "ac", "acb", "act",
                              "sel", "inv", "rec", "rect", "txd"})
      EXPECT_TRUE(qss.contains(themeColor(t, QString::fromLatin1(token)).name(), Qt::CaseInsensitive)) << token;
    for (const char* sel : {"QMainWindow", "QDockWidget::title", "QStatusBar", "QToolButton", "QPushButton", "QLineEdit",
                            "QMenu", "QScrollBar", "QTabBar", "QPushButton[kind=\"primary\"]", "QPushButton[kind=\"ghost\"]",
                            "QPushButton[kind=\"danger\"]", "QLineEdit[state=\"error\"]",
                            "QAbstractItemView::item:selected"})
      EXPECT_TRUE(qss.contains(QLatin1StringView(sel))) << sel;
  }
}

// 색은 토큰 표(ui/theme.cpp)에서만 나온다 — 다른 클라이언트 코드에 #RRGGBB 가 없어야 한다.
TEST(ThemeTokens, NoHexColorsOutsideTokenTable) {
  const QString root = QStringLiteral(NVR_SOURCE_DIR "/apps/nvr-client/src");
  static const QRegularExpression hex_re(QStringLiteral("#[0-9A-Fa-f]{6}(?![0-9A-Za-z])"));
  int files = 0;
  for (QDirIterator it(root, {QStringLiteral("*.cpp"), QStringLiteral("*.h")}, QDir::Files, QDirIterator::Subdirectories);
       it.hasNext();) {
    const QString path = it.next();
    if (path.endsWith(QStringLiteral("/ui/theme.cpp"))) continue;
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::ReadOnly)) << path.toStdString();
    const QString text = QString::fromUtf8(f.readAll());
    const auto m = hex_re.match(text);
    EXPECT_FALSE(m.hasMatch()) << path.toStdString() << ": " << m.captured(0).toStdString();
    ++files;
  }
  EXPECT_GT(files, 50);
}

TEST(ThemeFonts, UiFontAndTabularNumbers) {
  QFont f = uiFont(metrics::kTextBody, QFont::DemiBold);
  EXPECT_EQ(f.pixelSize(), 13);
  EXPECT_EQ(f.weight(), QFont::DemiBold);
  ASSERT_FALSE(f.families().isEmpty());
  EXPECT_EQ(f.families().first(), QStringLiteral("Malgun Gothic"));
  EXPECT_FALSE(f.isFeatureSet(QFont::Tag("tnum")));
  setTabularNumbers(f);
  EXPECT_EQ(f.featureValue(QFont::Tag("tnum")), 1u);
}

TEST(ThemeIcons, SvgIconsRenderAtEveryScale) {
  const QColor c = themeColor(Theme::Dark, u"tx2");
  for (const char* name : {"record-fill", "circle", "question", "flag-fill", "triangle-fill", "x-circle-fill",
                           "diamond-fill", "arrows-clockwise", "list", "magnifying-glass", "sun", "moon"}) {
    for (qreal dpr : {1.0, 1.25, 1.5, 2.0}) {
      const QPixmap pm = iconPixmap(QString::fromLatin1(name), metrics::kIcon, c, dpr);
      ASSERT_FALSE(pm.isNull()) << name << ' ' << dpr;
      // 비트맵을 늘리지 않고 장치 픽셀 크기로 그린다(흐림 방지)
      EXPECT_EQ(pm.width(), static_cast<int>(std::ceil(metrics::kIcon * dpr))) << name << ' ' << dpr;
      EXPECT_EQ(pm.devicePixelRatio(), dpr);
      const QImage img = pm.toImage();
      int opaque = 0;
      for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x) opaque += qAlpha(img.pixel(x, y)) > 100;
      EXPECT_GT(opaque, 0) << name << ' ' << dpr;
    }
  }
  EXPECT_TRUE(iconPixmap(QStringLiteral("nope"), 16, c, 1.0).isNull());

  // 상태 아이콘은 정한 색으로, 비활성은 45% 불투명도로
  const QImage normal = colorIcon(QStringLiteral("diamond-fill"), themeColor(Theme::Dark, u"rec")).pixmap(16).toImage();
  const QImage disabled =
      colorIcon(QStringLiteral("diamond-fill"), themeColor(Theme::Dark, u"rec")).pixmap(16, QIcon::Disabled).toImage();
  const QRgb center = normal.pixel(normal.width() / 2, normal.height() / 2);
  EXPECT_EQ(QColor(center).rgb(), themeColor(Theme::Dark, u"rec").rgb());
  EXPECT_NEAR(qAlpha(disabled.pixel(disabled.width() / 2, disabled.height() / 2)), 255 * kDisabledOpacity, 3);
  EXPECT_FALSE(themedIcon(QStringLiteral("list")).isNull());
  EXPECT_TRUE(themedIcon(QStringLiteral("nope")).isNull());

  const QIcon app = appIcon();
  EXPECT_TRUE(app.availableSizes().contains(QSize(16, 16)));
  EXPECT_TRUE(app.availableSizes().contains(QSize(256, 256)));
}

TEST_F(ThemeTest, SetThemeAppliesImmediately) {
  auto& tm = ThemeManager::instance();
  {
    // 앱 QSS 가 있으면 style() 이 QStyleSheetStyle 감싸개라 잠시 QSS 를 떼고 바탕 스타일(포커스 링 + Fusion)을 본다.
    const QString qss = qApp->styleSheet();
    qApp->setStyleSheet({});
    auto* style = qobject_cast<QProxyStyle*>(qApp->style());
    ASSERT_NE(style, nullptr);
    EXPECT_EQ(style->baseStyle()->name().toLower(), QStringLiteral("fusion"));
    EXPECT_EQ(style->pixelMetric(QStyle::PM_FocusFrameHMargin), metrics::kFocusRing + metrics::kFocusGap);
    qApp->setStyleSheet(qss);
  }
  EXPECT_EQ(QApplication::font().pixelSize(), metrics::kTextBody);
  QSignalSpy spy(&tm, &ThemeManager::themeChanged);

  tm.setTheme(Theme::Light);
  ASSERT_EQ(spy.count(), 1);
  EXPECT_EQ(spy.at(0).at(0).value<Theme>(), Theme::Light);
  EXPECT_EQ(tm.theme(), Theme::Light);
  EXPECT_EQ(qApp->palette().color(QPalette::Window), hex("#EDF0F4"));
  EXPECT_EQ(qApp->palette().color(QPalette::Highlight), hex("#1A66D1"));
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

// 포커스 링은 키보드로 옮겼을 때만, 스스로 포커스를 그리는 입력 상자에는 붙지 않는다.
TEST_F(ThemeTest, FocusRingOnlyForKeyboardFocus) {
  QWidget w;
  auto* lay = new QVBoxLayout(&w);
  auto* a = new QPushButton(QStringLiteral("가"), &w);
  auto* b = new QPushButton(QStringLiteral("나"), &w);
  auto* edit = new QLineEdit(&w);
  for (QWidget* c : {static_cast<QWidget*>(a), static_cast<QWidget*>(b), static_cast<QWidget*>(edit)}) {
    c->setFocusPolicy(Qt::StrongFocus);
    lay->addWidget(c);
  }
  w.show();
  w.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&w));

  a->setFocus(Qt::MouseFocusReason);
  EXPECT_EQ(focusRingTarget(), nullptr);
  QTest::keyClick(a, Qt::Key_Tab);
  ASSERT_TRUE(b->hasFocus());
  EXPECT_EQ(focusRingTarget(), b);
  QTest::keyClick(b, Qt::Key_Tab);
  ASSERT_TRUE(edit->hasFocus());
  EXPECT_EQ(focusRingTarget(), nullptr);  // 입력 상자는 :focus 테두리로 보인다
  QTest::keyClick(edit, Qt::Key_Backtab);
  EXPECT_EQ(focusRingTarget(), b);
  a->setFocus(Qt::MouseFocusReason);  // 마우스로 옮기면 링을 뗀다
  EXPECT_EQ(focusRingTarget(), nullptr);
  // 링 색 대비 3 이상(ac 를 선택 · 켜진 토글 바탕 위에서)
  for (Theme t : {Theme::Dark, Theme::Light})
    for (const char* bg : {"acb", "sel", "pn", "bg"})
      EXPECT_GE(contrast(themeColor(t, u"ac"), themeColor(t, QString::fromLatin1(bg))), 3.0) << bg;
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
