// 타임라인 ↔ 캔버스 Playback 레인 대조 시험(c1) — 녹화 공백은 의미 색 rec 빗금 + rec 테두리 + ⚠ "장애 공백",
// 연속 · 이벤트 녹화 막대는 lane · laneev(테마 토큰).
#include <QDateTime>
#include <QTest>
#include <gtest/gtest.h>

#include "support/qt_test_util.h"
#include "timeline/timeline_widget.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::timeline;

namespace {

constexpr qint64 kHour = 3600LL * 1'000'000;
const QTimeZone kKst(9 * 3600);

qint64 dayStart() { return QDateTime(QDate(2026, 10, 23), QTime(0, 0), kKst).toMSecsSinceEpoch() * 1000; }

int countNear(const QImage& img, const QRect& r, const QColor& c) {
  int n = 0;
  for (int y = r.top(); y <= r.bottom(); ++y)
    for (int x = r.left(); x <= r.right(); ++x) {
      const QColor p = img.pixelColor(x, y);
      if (std::abs(p.red() - c.red()) + std::abs(p.green() - c.green()) + std::abs(p.blue() - c.blue()) <= 12) ++n;
    }
  return n;
}

}  // namespace

TEST(TimelineFidelity, GapIsRedHatchContinuousIsLane) {
  test::tempDataDir();
  for (ui::Theme theme : {ui::Theme::Dark, ui::Theme::Light}) {
    ui::ThemeManager::instance().setTheme(theme);
    TimelineWidget w;
    w.setTimeZone(kKst);
    w.setRange(dayStart(), dayStart() + 24 * kHour);
    w.setLanes({{QStringLiteral("cam1"),
                 {{dayStart(), dayStart() + 6 * kHour, SpanKind::Continuous},
                  {dayStart() + 6 * kHour, dayStart() + 12 * kHour, SpanKind::Gap},
                  {dayStart() + 12 * kHour, dayStart() + 14 * kHour, SpanKind::Event}},
                 QStringLiteral("정문")}});
    w.resize(TimelineWidget::kLabelWidth + 1000 + TimelineWidget::kRightPad, 160);
    w.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&w));
    const QImage img = w.canvas()->grab().toImage();
    const int bar_y = TimelineWidget::kRulerHeight + 21;  // 막대(15~27)의 가운데 줄
    auto xAt = [&](double h) { return int(std::lround(w.xForTime(dayStart() + qint64(h * kHour)))); };
    const QColor rec = ui::themeColor(theme, u"rec");
    // 공백 오른쪽 절반(글자 자리 밖)에 rec 빗금이 있다 · 연속 구간에는 없다
    const QRect gap_right(xAt(9.5), bar_y - 4, xAt(11.5) - xAt(9.5), 8);
    EXPECT_GT(countNear(img, gap_right, rec), 20) << ui::themeId(theme).toStdString();
    const QRect cont(xAt(1), bar_y - 4, xAt(5) - xAt(1), 8);
    EXPECT_EQ(countNear(img, cont, rec), 0);
    EXPECT_GT(countNear(img, cont, ui::themeColor(theme, u"lane")), 100);
    EXPECT_GT(countNear(img, QRect(xAt(12.5), bar_y - 2, xAt(13.5) - xAt(12.5), 4), ui::themeColor(theme, u"laneev")), 50);
    // 공백 왼쪽 끝에는 ⚠ + "장애 공백" 글자(rect)가 얹힌다
    EXPECT_GT(countNear(img, QRect(xAt(6) + 2, bar_y - 5, 70, 10), ui::themeColor(theme, u"rect")), 5);
  }
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}
