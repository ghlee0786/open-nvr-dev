// 위젯 갤러리(K10) · 공용 부품 대조 그림 시험 — 갤러리가 두 테마에서 모든 부품 · 상태를 보이는지 확인하고,
// NVR_GRAB_DIR 가 있으면 캔버스 보드(Tokens 1440×1200 · AppBar 1440×72 · Help 340×260)와 같은 크기로 그려 PNG 로 남긴다.
//   $env:NVR_GRAB_DIR = "<폴더>"; ctest -R "^WidgetGallery\." → scripts/e2e-compare.ps1 -Board Tokens -Client <폴더>/tokens.png
// 화면 없이(QT_QPA_PLATFORM=offscreen) 돈다. 한글이 네모로 나오면 QT_QPA_FONTDIR 를 Windows 글꼴 폴더로 준다.
#include <map>

#include <QApplication>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QStatusBar>
#include <QTest>
#include <QToolButton>
#include <gtest/gtest.h>

#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/help_button.h"
#include "ui/kit/badge.h"
#include "ui/main_window.h"
#include "ui/metrics.h"
#include "ui/theme.h"
#include "ui/widget_gallery.h"

using namespace nvr::client;
using namespace nvr::client::ui;

namespace {

class WidgetGalleryTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ThemeManager::instance().setTheme(Theme::Dark);
  }
  void TearDown() override { ThemeManager::instance().setTheme(Theme::Dark); }
};

QString grabDir() {
  const QString dir = qEnvironmentVariable("NVR_GRAB_DIR");
  if (!dir.isEmpty()) QDir().mkpath(dir);
  return dir;
}

// 위젯을 정한 크기로 띄워 그린다(창에 올려야 QSS · 글꼴이 다 붙는다)
QImage shoot(QWidget& w, QSize size) {
  w.resize(size);
  w.show();
  EXPECT_TRUE(QTest::qWaitForWindowExposed(&w));
  QApplication::processEvents();
  return w.grab().toImage();
}

ResourceSnapshot canvasResources() {
  // 캔버스 AppBar 의 '이 PC' 값(CPU 18 · GPU 31 · RAM 39 · 디스크 62 · NET 31)
  ResourceSnapshot s;
  auto metric = [](ResourceKind k, double p, const char* d) {
    ResourceMetric r;
    r.kind = k;
    r.percent = p;
    r.detail = QString::fromUtf8(d);
    return r;
  };
  s.metrics = {metric(ResourceKind::Cpu, 18, "8코어 · 디코딩 스레드 4"),
               metric(ResourceKind::Gpu, 31, "하드웨어 디코더 12세션 · VRAM 2.1 / 8 GB"),
               metric(ResourceKind::Ram, 39, "12.4 / 32 GB"), metric(ResourceKind::Disk, 62, "C: 41% · 내보내기 D: 62%"),
               metric(ResourceKind::Net, 31, "수신 312 Mbps · 송신 2 Mbps · 1 GbE")};
  return s;
}

}  // namespace

// K10: 두 테마 모두 — 견본 31개(대비 기준 통과) · 버튼 3종 + 선택 · 위험 · 포커스 · 비활성(툴팁에 이유) · 작게 ·
// 아이콘 버튼 · ? · 입력 기본/포커스/오류 · 배지 12종 · 글자 척도 · tnum.
TEST_F(WidgetGalleryTest, ShowsEveryPartInBothThemes) {
  for (Theme t : {Theme::Dark, Theme::Light}) {
    ThemeManager::instance().setTheme(t);
    WidgetGallery g;
    shoot(g, QSize(720, 900));
    EXPECT_EQ(g.findChild<QLabel*>(QStringLiteral("galleryTheme"))->text(),
              t == Theme::Dark ? QStringLiteral("다크") : QStringLiteral("라이트"));
    const auto swatches = gallerySwatches();
    EXPECT_EQ(swatches.size(), 31u);
    for (const auto& s : swatches) {
      EXPECT_NE(g.findChild<QWidget*>(QStringLiteral("swatch_") + s.token), nullptr) << s.token.toStdString();
      if (s.need > 0) EXPECT_GE(s.ratio, s.need) << themeId(t).toStdString() << ' ' << s.token.toStdString();
    }
    for (const char* name : {"galleryPrimary", "gallerySecondary", "galleryGhost", "galleryChecked", "galleryDanger",
                             "galleryFocus", "galleryDisabled", "gallerySmall", "galleryIcon", "galleryHelp"})
      EXPECT_NE(g.findChild<QWidget*>(QString::fromLatin1(name)), nullptr) << name;
    EXPECT_EQ(g.findChild<QPushButton*>(QStringLiteral("galleryPrimary"))->property("kind").toString(), QStringLiteral("primary"));
    EXPECT_EQ(g.findChild<QPushButton*>(QStringLiteral("galleryDanger"))->property("kind").toString(), QStringLiteral("danger"));
    EXPECT_TRUE(g.findChild<QPushButton*>(QStringLiteral("galleryChecked"))->isChecked());
    auto* off = g.findChild<QPushButton*>(QStringLiteral("galleryDisabled"));
    EXPECT_FALSE(off->isEnabled());
    EXPECT_FALSE(off->toolTip().isEmpty());  // 비활성 = 툴팁에 이유
    // 작게 24 · 보통 28 — 상태가 바뀌어도 크기는 같다
    EXPECT_EQ(g.findChild<QPushButton*>(QStringLiteral("gallerySmall"))->height(), metrics::kControlSmall);
    EXPECT_EQ(g.findChild<QPushButton*>(QStringLiteral("gallerySecondary"))->height(), metrics::kControl);
    EXPECT_EQ(g.findChild<QPushButton*>(QStringLiteral("galleryChecked"))->height(), metrics::kControl);
    EXPECT_EQ(g.findChild<QLineEdit*>(QStringLiteral("galleryInputError"))->property("state").toString(),
              QStringLiteral("error"));
    EXPECT_EQ(g.findChildren<kit::Badge*>().size(), 12);
    EXPECT_EQ(g.findChild<QLabel*>(QStringLiteral("galleryTnum"))->font().featureValue(QFont::Tag("tnum")), 1u);
  }
}

// 영상 고정색 띠: 견본 14개 · 예시 영상(320×180)
TEST_F(WidgetGalleryTest, VideoStripListsVideoTokens) {
  VideoColorStrip strip;
  shoot(strip, QSize(1440, 230));
  for (const QString& token : videoTokenNames())
    EXPECT_NE(strip.findChild<QWidget*>(QStringLiteral("swatch_") + token), nullptr) << token.toStdString();
  EXPECT_EQ(strip.findChild<QWidget*>(QStringLiteral("videoSample"))->size(), QSize(320, 180));
}

// 캔버스 보드와 같은 크기의 그림(NVR_GRAB_DIR 가 있을 때만 남긴다 — 대조 이미지용)
TEST_F(WidgetGalleryTest, GrabBoardsForCanvasCompare) {
  const QString dir = grabDir();

  // Tokens 보드 1440×1200: 다크 | 라이트 (각 720) + 아래 영상 고정색 띠
  QImage tokens(1440, 1200, QImage::Format_ARGB32_Premultiplied);
  tokens.fill(videoColor(u"vbg"));
  QPainter tp(&tokens);
  int panel_h = 0;
  for (Theme t : {Theme::Dark, Theme::Light}) {
    ThemeManager::instance().setTheme(t);
    WidgetGallery g;
    g.resize(720, 960);
    const QImage img = shoot(g, QSize(720, g.sizeHint().height()));
    tp.drawImage(t == Theme::Dark ? 0 : 720, 0, img);
    panel_h = std::max(panel_h, img.height());
  }
  ThemeManager::instance().setTheme(Theme::Dark);
  {
    VideoColorStrip strip;
    tp.drawImage(0, panel_h, shoot(strip, QSize(1440, std::max(230, 1200 - panel_h))));
  }
  tp.end();
  EXPECT_GT(panel_h, 600);

  // AppBar 보드 1440×72(캔버스 값 · admin · 관제센터 A)
  std::map<Theme, QImage> bars;
  for (Theme t : {Theme::Dark, Theme::Light}) {
    ThemeManager::instance().setTheme(t);
    AppBar bar;
    bar.setTitle(QStringLiteral("NVR Client"));
    bar.setUser(QStringLiteral("admin"));
    bar.setCrumb(QStringLiteral("관제센터 A"));
    bar.setResources(canvasResources());
    bars[t] = shoot(bar, QSize(1440, metrics::kAppBar + metrics::kMenuBar));
    EXPECT_EQ(bars[t].size(), QSize(1440, 72));
    // 테마 세그먼트는 줄 높이로 늘어나지 않는다(캔버스 30)
    EXPECT_LE(bar.findChild<QWidget*>(QStringLiteral("themeSegment"))->height(), metrics::kControlSmall + 3 * metrics::kSpace2xs);
    // 메뉴 항목 · 작업 공간은 '글자 + 좌우 여백' 폭(캔버스) — 기본 QToolButton 폭보다 좁다
    auto* file = bar.findChild<QToolButton*>(QStringLiteral("menuBar_파일"));
    EXPECT_LE(file->width(), QFontMetrics(uiFont(metrics::kTextBody)).horizontalAdvance(file->text()) +
                                 2 * metrics::kMenuItemPadX + 2 * metrics::kSpaceXs);
  }

  // Help 보드 340×260: ? 를 누른 상태(팝업은 따로 뜬 창이라 같은 자리에 붙여 그린다)
  std::map<Theme, QImage> helps;
  for (Theme t : {Theme::Dark, Theme::Light}) {
    ThemeManager::instance().setTheme(t);
    QWidget host;
    host.setAttribute(Qt::WA_StyledBackground);
    host.setObjectName(QStringLiteral("helpHost"));
    host.setStyleSheet(QStringLiteral("#helpHost { background: %1; }").arg(themeColor(t, u"bg").name()));
    auto* help = new HelpButton(QStringLiteral("도움말"), QStringLiteral("이 영역에 대한 안내가 여기에 나온다."),
                                QStringLiteral("규칙 · 단축키 · 예외"), &host);
    help->move(metrics::kSpaceSm, 0);
    QImage img = shoot(host, QSize(340, 260));
    help->click();
    QApplication::processEvents();
    QFrame* popup = help->popup();
    ASSERT_NE(popup, nullptr);
    popup->findChild<QToolButton*>(QStringLiteral("helpMore"))->click();  // 캔버스는 '자세히' 를 펼쳐 보인다
    QApplication::processEvents();
    img = host.grab().toImage();
    QPainter hp(&img);
    hp.drawImage(host.mapFromGlobal(popup->pos()), popup->grab().toImage());
    hp.end();
    // 팝업 바탕은 pn(투명 창이지만 PopupFrame 이 그린다 — 예전에는 비어 있었다)
    const QImage pop = popup->grab().toImage();
    EXPECT_EQ(QColor(pop.pixel(pop.width() / 2, pop.height() - metrics::kSpaceXs)).rgb(), themeColor(t, u"pn").rgb());
    helps[t] = img;
    popup->close();
  }
  ThemeManager::instance().setTheme(Theme::Dark);

  if (dir.isEmpty()) return;
  ASSERT_TRUE(tokens.save(dir + QStringLiteral("/tokens.png")));
  for (Theme t : {Theme::Dark, Theme::Light}) {
    ASSERT_TRUE(bars[t].save(dir + QStringLiteral("/appbar-%1.png").arg(themeId(t))));
    ASSERT_TRUE(helps[t].save(dir + QStringLiteral("/help-%1.png").arg(themeId(t))));
  }
  // 리소스 팝업 · 상태 표시줄은 보드가 따로 없어 눈 확인용으로만 남긴다
  AppBar bar;
  bar.setResources(canvasResources());
  shoot(bar, QSize(1440, 72));
  bar.findChild<QToolButton*>(QStringLiteral("badgeCpu"))->click();
  QApplication::processEvents();
  QImage res(bar.resourcePopup()->size(), QImage::Format_ARGB32_Premultiplied);
  res.fill(themeColor(Theme::Dark, u"bg"));
  QPainter rp(&res);
  rp.drawImage(0, 0, bar.resourcePopup()->grab().toImage());
  rp.end();
  ASSERT_TRUE(res.save(dir + QStringLiteral("/resource-popup-dark.png")));
  bar.resourcePopup()->close();
  MainWindow mw;
  mw.addStatusWidget(new QLabel(QStringLiteral("노드 A · Active")));
  mw.addStatusWidget(new QLabel(QStringLiteral("녹화 45/48")));
  mw.addToolWindow(QStringLiteral("health"), QStringLiteral("시스템 상태"), nullptr);
  const QImage win = shoot(mw, QSize(1440, 300));
  ASSERT_TRUE(win.save(dir + QStringLiteral("/mainwindow-dark.png")));
}
