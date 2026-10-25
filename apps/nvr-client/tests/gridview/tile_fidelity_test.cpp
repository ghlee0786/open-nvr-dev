// 타일 ↔ 캔버스 Tile 보드(T0–T10) 대조 시험(c1) — 상태마다 기호(SVG 아이콘) + 글자 · 영상 고정색, 가운데 안내,
// 아래 OSD · 스트림 칩, 테두리(선택 = vac 2px 안쪽 + 검정 1px 바깥 · 이벤트 vevl 2px · 끊김 vbl 1px).
#include <QApplication>
#include <QSettings>
#include <QTest>
#include <gtest/gtest.h>

#include "common/clock.h"
#include "gridview/tile_widget.h"
#include "support/qt_test_util.h"
#include "ui/icons.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::gridview;
using Conn = LiveStatus::Conn;
using S = TileState;

namespace {

class TileFidelityTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    layout::Cell c;
    c.camera = "cam1";
    tile.setCell(c);
    tile.setLabel({QStringLiteral("정문 PTZ-01"), {}, true});
    handle = new LiveHandle(&tile);
    tile.setHandle(handle);
    tile.resize(320, 180);
  }

  void setConn(Conn conn, int attempt = 0) {
    LiveStatus s;
    s.conn = conn;
    s.attempt = attempt;
    handle->setStatus(s);
  }

  // 배지 하나 찾기(글자로)
  const TileBadge* badge(const QString& text) {
    badges = tile.badges();
    for (const auto& b : badges)
      if (b.text == text) return &b;
    return nullptr;
  }

  TileWidget tile;
  LiveHandle* handle = nullptr;
  std::vector<TileBadge> badges;
};

QColor vc(QStringView t) { return ui::videoColor(t); }

bool close(const QColor& a, const QColor& b, int tol = 24) {
  return std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) + std::abs(a.blue() - b.blue()) <= tol;
}

}  // namespace

// 상태 기호 + 글자 + 영상 고정색(캔버스: T1 ● REC · T10 ○ 녹화 안 됨 · T4 ✕ 끊김 · T5 ✕ 인증 · T0 … 연결 중 · T3 ⚑ 유형 시각)
TEST_F(TileFidelityTest, StateBadgesHaveSymbolAndText) {
  setConn(Conn::Live);
  tile.setRecording(true);
  const TileBadge* rec = badge(QStringLiteral("REC"));
  ASSERT_NE(rec, nullptr);
  EXPECT_EQ(rec->icon, QStringLiteral("record-fill"));
  EXPECT_EQ(rec->icon_color, vc(u"vrecl"));
  EXPECT_EQ(rec->text_color, vc(u"vrec"));

  tile.setRecording(false);
  const TileBadge* norec = badge(QStringLiteral("녹화 안 됨"));
  ASSERT_NE(norec, nullptr);
  EXPECT_EQ(norec->icon, QStringLiteral("circle"));
  EXPECT_EQ(norec->text_color, vc(u"vtx3"));

  tile.flashEvent(QStringLiteral("모션"), wallUs());
  ASSERT_FALSE(tile.badges().empty());
  EXPECT_EQ(tile.badges()[0].icon, QStringLiteral("flag-fill"));
  EXPECT_EQ(tile.badges()[0].text_color, vc(u"vev"));

  // T4 끊김: 상단 "끊김"(x-circle) + 가운데 원인 · 회차(vrec)
  setConn(Conn::Reconnecting, 3);
  const TileBadge* off = badge(QStringLiteral("끊김"));
  ASSERT_NE(off, nullptr);
  EXPECT_EQ(off->icon, QStringLiteral("x-circle-fill"));
  EXPECT_EQ(off->text_color, vc(u"vrec"));
  EXPECT_TRUE(tile.messageText().contains(QStringLiteral("3회차")));
  EXPECT_EQ(tile.messageIcon(), QStringLiteral("x-circle-fill"));

  // T5 인증 실패: 상단 "인증"(끊김 대신)
  setConn(Conn::AuthFailed);
  EXPECT_NE(badge(QStringLiteral("인증")), nullptr);
  EXPECT_EQ(badge(QStringLiteral("끊김")), nullptr);
  EXPECT_EQ(badge(QStringLiteral("인증"))->icon, QStringLiteral("x-circle-fill"));

  // T0 연결 중: 상단 "… 연결 중"(vtx3) + 가운데 경과 ms
  setConn(Conn::Connecting);
  const TileBadge* connecting = badge(QStringLiteral("… 연결 중"));
  ASSERT_NE(connecting, nullptr);
  EXPECT_EQ(connecting->text_color, vc(u"vtx3"));
  EXPECT_TRUE(tile.messageText().startsWith(QStringLiteral("연결 중 · "))) << tile.messageText().toStdString();
  EXPECT_TRUE(tile.messageText().endsWith(QStringLiteral(" ms")));

  // 모든 배지는 글자가 있고, 아이콘이 있으면 리소스의 SVG 다
  for (Conn c : {Conn::Live, Conn::Reconnecting, Conn::AuthFailed, Conn::Connecting}) {
    setConn(c);
    for (const auto& b : tile.badges()) {
      EXPECT_FALSE(b.text.isEmpty());
      if (!b.icon.isEmpty()) EXPECT_FALSE(ui::iconPixmap(b.icon, 12, Qt::white, 1.0).isNull()) << b.icon.toStdString();
    }
  }
}

// T8 디코더 과부하: 상단 I-ONLY + 가운데 "I-frame 전용 표시 중". T6 권한 없음: 가운데 안내만.
TEST_F(TileFidelityTest, CenterMessagesFollowCanvas) {
  setConn(Conn::Live);
  EXPECT_TRUE(tile.messageText().isEmpty());
  emit handle->pipeline()->overloadChanged(true);
  EXPECT_TRUE(tile.states().count(S::T8DecoderOverload));
  EXPECT_EQ(tile.messageText(), QStringLiteral("I-frame 전용 표시 중"));
  EXPECT_TRUE(tile.badgeText().contains(QStringLiteral("I-ONLY")));
  emit handle->pipeline()->overloadChanged(false);
  EXPECT_TRUE(tile.messageText().isEmpty());

  tile.setLabel({QStringLiteral("정문 PTZ-01"), {}, false});
  EXPECT_EQ(tile.states(), (std::set<S>{S::T6Forbidden}));
  EXPECT_EQ(tile.messageText(), QStringLiteral("볼 권한 없음"));
  EXPECT_TRUE(tile.messageIcon().isEmpty());
}

// 아래 칩: 왼쪽 OSD 시각 · 오른쪽 "SUB 1920×1080 · 25fps"(단계와 해상도는 한 덩어리). streamText 는 둘을 이은 것.
TEST_F(TileFidelityTest, OsdAndStreamChips) {
  LiveStatus s;
  s.conn = Conn::Live;
  s.video_size = QSize(1920, 1080);
  s.fps = 25;
  handle->setStatus(s);
  EXPECT_EQ(tile.osdText(), QString());  // 아직 프레임 없음
  EXPECT_EQ(tile.streamInfoText(), QStringLiteral("SUB 1920×1080 · 25fps"));
  EXPECT_EQ(tile.streamText(), QStringLiteral("SUB · 1920×1080 · 25fps"));
  s.main_stream = true;
  handle->setStatus(s);
  EXPECT_EQ(tile.streamInfoText(), QStringLiteral("MAIN 1920×1080 · 25fps"));
}

// 테두리 · 이름 줄을 실제로 그려 본다(영상 고정색 — 테마와 무관)
TEST_F(TileFidelityTest, BordersAndTitleBandPaintVideoColors) {
  setConn(Conn::Live);
  tile.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&tile));

  tile.setSelected(true);
  QImage img = tile.grab().toImage();
  // 선택: 바깥 1px 검정 + 그 안쪽 2px vac(밝은 영상에서도 보이게)
  EXPECT_TRUE(close(img.pixelColor(160, 0), Qt::black)) << img.pixelColor(160, 0).name().toStdString();
  EXPECT_TRUE(close(img.pixelColor(160, 1), vc(u"vac"))) << img.pixelColor(160, 1).name().toStdString();
  EXPECT_TRUE(close(img.pixelColor(160, 2), vc(u"vac")));
  tile.setSelected(false);

  // 이벤트: vevl 2px
  tile.flashEvent(QStringLiteral("모션"), wallUs());
  img = tile.grab().toImage();
  EXPECT_TRUE(close(img.pixelColor(0, 90), vc(u"vevl"))) << img.pixelColor(0, 90).name().toStdString();

  // 끊김: vbl 1px(이벤트가 없을 때)
  TileWidget plain;
  layout::Cell c;
  c.camera = "cam2";
  plain.setCell(c);
  auto* h = new LiveHandle(&plain);
  plain.setHandle(h);
  LiveStatus s;
  s.conn = Conn::Reconnecting;
  h->setStatus(s);
  plain.resize(320, 180);
  plain.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&plain));
  img = plain.grab().toImage();
  EXPECT_TRUE(close(img.pixelColor(0, 90), vc(u"vbl"))) << img.pixelColor(0, 90).name().toStdString();

  // 이름 줄은 vov 바탕(영상 위 글자는 늘 바탕 위) — 테마를 바꿔도 같다
  const QColor band_dark = img.pixelColor(200, 4);
  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  img = plain.grab().toImage();
  EXPECT_EQ(img.pixelColor(200, 4), band_dark);
}

// T3 이벤트 테두리는 1Hz 로 깜박이고(켜짐 500 · 꺼짐 500), 움직임 줄이기면 깜박이지 않는다(3px 로 유지).
TEST_F(TileFidelityTest, EventBorderBlinksAtOneHertz) {
  const QString ini = test::tempDataDir() + QStringLiteral("/client.ini");
  QSettings(ini, QSettings::IniFormat).setValue(QStringLiteral("ui/reduce_motion"), false);
  setConn(Conn::Live);
  EXPECT_FALSE(tile.eventBorderOn());
  const int64_t start = monoUs();
  tile.flashEvent(QStringLiteral("모션"), wallUs());
  // 1.6초 동안 재며 반 주기마다 켜짐 · 꺼짐이 바뀌는지 본다(경계 근처 표본은 건너뛴다 — 부하에 흔들리지 않게)
  int on = 0, off = 0;
  while (monoUs() - start < 1'600'000) {
    const int64_t before = (monoUs() - start) / 1000;
    const bool shown = tile.eventBorderOn();
    const int64_t after = (monoUs() - start) / 1000;
    if (before / 500 == after / 500 && before % 500 > 30 && before % 500 < 470) {
      EXPECT_EQ(shown, (before / 500) % 2 == 0) << before << " ms";
      (shown ? on : off)++;
    }
    QTest::qWait(20);
  }
  EXPECT_GT(on, 0);
  EXPECT_GT(off, 0);

  QSettings(ini, QSettings::IniFormat).setValue(QStringLiteral("ui/reduce_motion"), true);
  QTest::qWait(500);
  EXPECT_TRUE(tile.eventBorderOn());  // 줄이기 — 늘 켜짐
  EXPECT_TRUE(tile.states().count(S::T3Event));
}
