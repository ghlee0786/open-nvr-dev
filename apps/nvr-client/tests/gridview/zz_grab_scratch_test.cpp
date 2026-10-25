// 임시 — 타일 눈 확인용 grab(작업 끝에 지운다)
#include <QApplication>
#include <QTest>
#include <gtest/gtest.h>

#include "common/clock.h"
#include "gridview/tile_widget.h"
#include "support/qt_test_util.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::gridview;
using Conn = LiveStatus::Conn;

TEST(ZzGrab, Tiles) {
  const QString dir = qEnvironmentVariable("NVR_GRAB_DIR");
  if (dir.isEmpty()) GTEST_SKIP();
  test::tempDataDir();
  struct Case {
    const char* name;
    Conn conn;
    int what;  // 0 rec · 1 norec · 2 sel · 3 event · 4 reconnect · 5 auth · 6 forbidden · 7 main · 8 ionly · 9 drop · 10 connecting
  };
  const Case cases[] = {{"T1", Conn::Live, 0},         {"T10", Conn::Live, 1}, {"T2", Conn::Live, 2},
                        {"T3", Conn::Live, 3},         {"T4", Conn::Reconnecting, 4}, {"T5", Conn::AuthFailed, 5},
                        {"T6", Conn::Live, 6},         {"T7", Conn::Live, 7}, {"T8", Conn::Live, 8},
                        {"T9", Conn::Live, 9},         {"T0", Conn::Connecting, 10}};
  for (const auto& c : cases) {
    TileWidget t;
    layout::Cell cell;
    if (c.what != 9) cell.camera = "cam";
    t.setCell(cell);
    t.setLabel({QStringLiteral("정문 PTZ-01"), {}, c.what != 6});
    auto* h = new LiveHandle(&t);
    if (c.what != 9 && c.what != 6) t.setHandle(h);
    LiveStatus s;
    s.conn = c.conn;
    s.video_size = QSize(640, 360);
    s.attempt = 3;
    s.reason = QStringLiteral("network");
    s.next_retry_us = monoUs() + 8'000'000;
    if (c.what == 7) s.main_stream = true, s.video_size = QSize(2560, 1440);
    if (c.what == 8) s.i_only = true;
    h->setStatus(s);
    t.setRecording(c.what == 1 ? std::optional<bool>(false) : std::optional<bool>(true));
    if (c.what == 2) t.setSelected(true);
    if (c.what == 3) t.flashEvent(QStringLiteral("모션"), wallUs());
    if (c.what == 9) t.setDropTarget(true);
    t.resize(320, 160);
    t.show();
    QTest::qWaitForWindowExposed(&t);
    QApplication::processEvents();
    t.grab().save(dir + QStringLiteral("/tile-%1.png").arg(QString::fromLatin1(c.name)));
  }
}
