// 위젯 갤러리(K10) · 공용 부품 대조 그림 시험 — 갤러리가 두 테마에서 모든 부품 · 상태를 보이는지 확인하고,
// NVR_GRAB_DIR 가 있으면 캔버스 보드(Tokens 1440×1200 · AppBar 1440×72 · AppBar {"res":true} 1440×300 · Help 340×260)와
// 같은 크기로 그려 PNG 로 남긴다. 상태 표시줄은 캔버스 Main 의 아래 줄과 견줄 띠(statusbar-dark.png)를 남긴다.
//   $env:NVR_GRAB_DIR = "<폴더>"; ctest -R "^WidgetGallery\." → scripts/e2e-compare.ps1 -Board Tokens -Client <폴더>/tokens.png
// 화면 없이(QT_QPA_PLATFORM=offscreen) 돈다. 한글이 네모로 나오면 QT_QPA_FONTDIR 를 Windows 글꼴 폴더로 준다.
#include <map>

#include <QApplication>
#include <QDir>
#include <QFontInfo>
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
#include "ui/icons.h"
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
  s.metrics.back().value = QStringLiteral("312M");  // NET 은 처리량(캔버스 "312M") — 수준은 percent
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
    // 의미 배지 — 캔버스 Tokens 보드의 아홉 개, 한 줄(같은 y)
    const auto badges = g.findChildren<kit::Badge*>();
    ASSERT_EQ(badges.size(), 9);
    for (auto* b : badges) EXPECT_EQ(b->y(), badges.first()->y());
    EXPECT_EQ(g.findChild<QLabel*>(QStringLiteral("galleryTnum"))->font().featureValue(QFont::Tag("tnum")), 1u);
    // 글자 척도 제목에 글꼴 이름(캔버스 "본문 Pretendard · 코드 IBM Plex Mono") — 이 PC 에서 실제로 그리는 글꼴
    const QString type_head = g.findChild<QLabel*>(QStringLiteral("galleryTypeHeading"))->text();
    EXPECT_TRUE(type_head.contains(QStringLiteral("본문 ") + QFontInfo(uiFont(metrics::kTextBody)).family()))
        << type_head.toStdString();
    EXPECT_TRUE(type_head.contains(QStringLiteral("코드 "))) << type_head.toStdString();
    // 아이콘 버튼 = 해 모양(캔버스) · 오류 입력 아래 아이콘 = x(캔버스 ×)
    auto* icon_button = g.findChild<QToolButton*>(QStringLiteral("galleryIcon"));
    ASSERT_NE(icon_button, nullptr);
    EXPECT_EQ(icon_button->icon().pixmap(metrics::kIcon).toImage(),
              themedIcon(QStringLiteral("sun")).pixmap(metrics::kIcon).toImage());
    EXPECT_EQ(icon_button->accessibleName(), QStringLiteral("설정"));
    EXPECT_NE(g.findChild<QLabel*>(QStringLiteral("galleryInputErrorIcon")), nullptr);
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

  // Help 보드 340×260: 캔버스 Help 의 기본값(제목 "도움말" · 안내 · detail 없음)을 {"open":true} 로 연 모양.
  // 캔버스는 바탕을 칠하지 않은 페이지(흰색) 왼쪽 위에 ? 를 두고 팝업은 top 24 · left -6 — 같은 자리에 붙여 그린다.
  // detail 이 있는 모양(자세히 머리 · 글)은 보드에 없어 help-detail-*.png 로 따로 남긴다.
  std::map<Theme, QImage> helps, details;
  for (Theme t : {Theme::Dark, Theme::Light}) {
    ThemeManager::instance().setTheme(t);
    for (bool with_detail : {false, true}) {
      QWidget host;
      host.setAttribute(Qt::WA_StyledBackground);
      host.setObjectName(QStringLiteral("helpHost"));
      host.setStyleSheet(QStringLiteral("#helpHost { background: %1; }").arg(QColor(Qt::white).name()));
      auto* help = new HelpButton(QStringLiteral("도움말"), QStringLiteral("이 영역에 대한 안내가 여기에 나온다."),
                                  with_detail ? QStringLiteral("규칙 · 단축키 · 예외") : QString(), &host);
      help->move(0, 0);
      QImage img = shoot(host, QSize(340, 260));
      help->click();
      QApplication::processEvents();
      PopupFrame* popup = help->popup();
      ASSERT_NE(popup, nullptr);
      img = host.grab().toImage();
      QPainter hp(&img);
      hp.drawImage(host.mapFromGlobal(popup->pos()), popup->grab().toImage());
      hp.end();
      // 판 바탕은 pn(투명 창이지만 PopupFrame 이 그린다), 판 아래 그림자 여백은 sh 로 흐린 그림자(e1)
      const QImage pop = popup->grab().toImage();
      const QRect panel = popup->panelRect();
      EXPECT_EQ(QColor(pop.pixel(panel.center().x(), panel.bottom() - metrics::kSpaceXs)).rgb(), themeColor(t, u"pn").rgb());
      EXPECT_GT(qAlpha(pop.pixel(panel.center().x(), panel.bottom() + metrics::kShadowE1Y)), 0);
      EXPECT_EQ(qAlpha(pop.pixel(0, 0)), 0);  // 모서리 끝은 투명
      (with_detail ? details : helps)[t] = img;
      popup->close();
    }
  }
  ThemeManager::instance().setTheme(Theme::Dark);

  // 리소스 팝업: 캔버스 AppBar {"res":true} 와 같은 자리(바 오른쪽 10 · 위 44) — 1440×300 에 바와 함께 그린다
  QImage res(1440, 300, QImage::Format_ARGB32_Premultiplied);
  res.fill(Qt::white);
  {
    AppBar bar;
    bar.setTitle(QStringLiteral("NVR Client"));
    bar.setUser(QStringLiteral("admin"));
    bar.setCrumb(QStringLiteral("관제센터 A"));
    bar.setServerName(QStringLiteral("NODE-A"));
    bar.setResources(canvasResources());
    QPainter rp(&res);
    rp.drawImage(0, 0, shoot(bar, QSize(1440, 72)));
    bar.findChild<QToolButton*>(QStringLiteral("badgeCpu"))->click();
    QApplication::processEvents();
    PopupFrame* popup = bar.resourcePopup();
    ASSERT_NE(popup, nullptr);
    EXPECT_EQ(popup->findChild<QToolButton*>(QStringLiteral("scopeServer"))->text(), QStringLiteral("서버 NODE-A"));
    EXPECT_EQ(popup->findChild<QLabel*>(QStringLiteral("popupValueNet"))->text(), QStringLiteral("312M"));
    rp.drawImage(bar.mapFromGlobal(popup->pos()), popup->grab().toImage());
    rp.end();
    popup->close();
  }

  // 상태 표시줄: 캔버스 Main 아래 줄과 같은 항목(조립이 넣는 것은 같은 글의 QLabel 로 흉내)
  QImage status;
  {
    MainWindow mw;
    mw.appBar()->setTitle(QStringLiteral("NVR Client"));
    mw.appBar()->setUser(QStringLiteral("admin"));
    mw.appBar()->setCrumb(QStringLiteral("관제센터 A"));
    mw.appBar()->setResources(canvasResources());
    QLabel* last_item = nullptr;
    auto item = [&](const QString& text, const char* token = nullptr) {
      auto* l = new QLabel(text);
      if (token) l->setStyleSheet(QStringLiteral("color: %1;").arg(themeColor(Theme::Dark, QString::fromLatin1(token)).name()));
      mw.addStatusWidget(l);
      last_item = l;
    };
    item(QStringLiteral("● NODE-A Active"), "okt");
    item(QStringLiteral("● NODE-B Standby · 지연 0.4초"));
    item(QStringLiteral("연결 46/48"));
    item(QStringLiteral("녹화 45/48"));
    item(QStringLiteral("▲ 저장 F: 88% · 보존 약 41일"), "evt");
    item(QStringLiteral("디코더 HW"));
    item(QStringLiteral("● 암호 모듈 정상"));
    mw.addToolWindow(QStringLiteral("health"), QStringLiteral("시스템 상태"), nullptr);
    const QImage win = shoot(mw, QSize(1440, 300));
    QStatusBar* sb = mw.statusBar();
    // 캔버스처럼 항목 → ? 는 왼쪽부터, [시스템 상태] · 시각은 오른쪽 끝
    auto* help = sb->findChild<HelpButton*>(QStringLiteral("statusHelp"));
    auto* clock = sb->findChild<QLabel*>(QStringLiteral("statusClock"));
    ASSERT_TRUE(help && clock);
    const int help_x = help->mapTo(sb, QPoint(0, 0)).x();
    const int last_right = last_item->mapTo(sb, QPoint(last_item->width(), 0)).x();
    EXPECT_GE(help_x, last_right);
    EXPECT_LE(help_x - last_right, metrics::kSpaceXl);  // ? 는 마지막 항목 바로 뒤(캔버스 gap 16)
    EXPECT_GT(clock->mapTo(sb, QPoint(0, 0)).x(), sb->width() * 3 / 4);
    status = win.copy(QRect(sb->mapTo(&mw, QPoint(0, 0)), sb->size()));
  }

  if (dir.isEmpty()) return;
  ASSERT_TRUE(tokens.save(dir + QStringLiteral("/tokens.png")));
  for (Theme t : {Theme::Dark, Theme::Light}) {
    ASSERT_TRUE(bars[t].save(dir + QStringLiteral("/appbar-%1.png").arg(themeId(t))));
    ASSERT_TRUE(helps[t].save(dir + QStringLiteral("/help-%1.png").arg(themeId(t))));
    ASSERT_TRUE(details[t].save(dir + QStringLiteral("/help-detail-%1.png").arg(themeId(t))));
  }
  ASSERT_TRUE(res.save(dir + QStringLiteral("/appbar-res-dark.png")));
  ASSERT_TRUE(status.save(dir + QStringLiteral("/statusbar-dark.png")));
}
