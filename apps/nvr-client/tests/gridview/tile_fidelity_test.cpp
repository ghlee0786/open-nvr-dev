// 타일 ↔ 캔버스 Tile 보드(T0–T13 · T3s) 대조 시험 — 상태마다 기호(SVG 아이콘) + 글자 · 영상 고정색, 가운데 안내,
// 아래 OSD · 스트림 칩, 테두리(선택 = vac 2px 안쪽 + 검정 1px 바깥 · 이벤트 vevl 2px · 끊김 vbl 1px),
// T3 깜박임 1Hz · 움직임 줄이기(깜박임 대신 3px 10초 → 2px). 시간은 가짜 시계로 잰다(실제 시간을 기다리지 않는다).
#include <QApplication>
#include <QRegularExpression>
#include <QSettings>
#include <QTest>
#include <gtest/gtest.h>

#include "common/clock.h"
#include "gridview/tile_widget.h"
#include "support/qt_test_util.h"
#include "support/sample_video.h"
#include "ui/icons.h"
#include "ui/motion.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::gridview;
using Conn = LiveStatus::Conn;
using S = TileState;

namespace {

class TileFidelityTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ini = test::tempDataDir() + QStringLiteral("/client.ini");
    setReduceMotion(false);
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    tile.setClock({[this] { return mono; }, [this] { return wall; }});
    layout::Cell c;
    c.camera = "cam1";
    tile.setCell(c);
    tile.setLabel({QStringLiteral("정문 PTZ-01"), {}, true});
    handle = new LiveHandle(&tile);
    tile.setHandle(handle);
    tile.resize(320, 180);
    // 화면이 한 장은 와야 Live 가 '연결 중(T0 — 첫 I-frame 대기)' 이 아니다
    StreamInfo info;
    info.codec = nvr::Codec::H264;
    info.width = 640, info.height = 360;
    handle->pipeline()->setStreamInfo(info);
    for (const auto& f : test::makeSampleStream(nvr::Codec::H264, 640, 360, 30, 10)) handle->pipeline()->pushFrame(f);
    ASSERT_TRUE(test::waitFor([&] { return handle->pipeline()->slot()->latest() != nullptr; }, 10000));
  }

  void setReduceMotion(bool on) { QSettings(ini, QSettings::IniFormat).setValue(QStringLiteral("ui/reduce_motion"), on); }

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

  QString ini;
  int64_t mono = 1'000'000'000'000, wall = wallUs();
  TileWidget tile;
  LiveHandle* handle = nullptr;
  std::vector<TileBadge> badges;
};

QColor vc(QStringView t) { return ui::videoColor(t); }

bool close(const QColor& a, const QColor& b, int tol = 24) {
  return std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) + std::abs(a.blue() - b.blue()) <= tol;
}

}  // namespace

// 상태 기호 + 글자 + 영상 고정색(캔버스: T1 ● REC · T10 ○ 녹화 안 됨 · T4 ✕ 끊김 · T5 ✕ 인증 · T0 … 연결 중 ·
// T3 ⚑ 유형 시각 · T3s ◆ 심각 · T11 ⚠ 녹화 공백 n초 · T12 … 확인 중)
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

  tile.setRecordingState(RecordingState::Gap, wall - 12'000'000);
  const TileBadge* gap = badge(QStringLiteral("녹화 공백 12초"));
  ASSERT_NE(gap, nullptr);
  EXPECT_EQ(gap->icon, QStringLiteral("warning"));  // ⚠ — ▲(주의)와 다른 모양
  EXPECT_EQ(gap->text_color, vc(u"vrec"));
  tile.setRecording(true);

  tile.flashEvent(QStringLiteral("모션"), wall);
  ASSERT_FALSE(tile.badges().empty());
  EXPECT_EQ(tile.badges()[0].icon, QStringLiteral("flag-fill"));
  EXPECT_EQ(tile.badges()[0].text_color, vc(u"vev"));
  tile.clearEvent();
  tile.flashEvent(QStringLiteral("침입"), wall, true);
  EXPECT_EQ(tile.badges()[0].icon, QStringLiteral("diamond-fill"));
  EXPECT_TRUE(tile.badges()[0].text.startsWith(QStringLiteral("심각 침입 ")));
  tile.clearEvent();

  // T4 끊김: 상단 "끊김"(x-circle) + 가운데 원인 · 회차(vrec)
  setConn(Conn::Reconnecting, 3);
  const TileBadge* off = badge(QStringLiteral("끊김"));
  ASSERT_NE(off, nullptr);
  EXPECT_EQ(off->icon, QStringLiteral("x-circle-fill"));
  EXPECT_EQ(off->text_color, vc(u"vrec"));
  EXPECT_TRUE(tile.messageText().startsWith(QStringLiteral("연결 끊김 · 3회차"))) << tile.messageText().toStdString();
  EXPECT_EQ(tile.streamText(), QStringLiteral("—"));

  // T5 인증 실패: 상단 "인증"(끊김 대신)
  setConn(Conn::AuthFailed);
  EXPECT_NE(badge(QStringLiteral("인증")), nullptr);
  EXPECT_EQ(badge(QStringLiteral("끊김")), nullptr);
  EXPECT_EQ(badge(QStringLiteral("인증"))->icon, QStringLiteral("x-circle-fill"));
  EXPECT_TRUE(tile.messageText().startsWith(QStringLiteral("카메라 인증 실패")));

  // T0 연결 중: 상단 "… 연결 중"(vtx3) + 가운데 단계 · 경과 ms(캔버스 "첫 I-frame 대기\n320 ms")
  setConn(Conn::Connecting);
  const TileBadge* connecting = badge(QStringLiteral("… 연결 중"));
  ASSERT_NE(connecting, nullptr);
  EXPECT_EQ(connecting->text_color, vc(u"vtx3"));
  mono += 320'000;
  EXPECT_EQ(tile.messageText(), QStringLiteral("스트림 요청\n320 ms"));

  // T12 서버 전환: "… 확인 중" + ⟳ 아이콘 안내
  setConn(Conn::Live);
  tile.setFailover(true);
  EXPECT_EQ(tile.badgeText(), QStringLiteral("… 확인 중"));
  EXPECT_EQ(tile.messageIcon(), QStringLiteral("arrows-clockwise"));
  tile.setFailover(false);

  // 모든 배지는 글자가 있고, 아이콘이 있으면 리소스의 SVG 다(글꼴 글리프가 아니다)
  for (Conn c : {Conn::Live, Conn::Reconnecting, Conn::AuthFailed, Conn::Connecting}) {
    setConn(c);
    for (const auto& b : tile.badges()) {
      EXPECT_FALSE(b.text.isEmpty());
      if (!b.icon.isEmpty()) EXPECT_FALSE(ui::iconPixmap(b.icon, 12, Qt::white, 1.0).isNull()) << b.icon.toStdString();
    }
  }
}

// T8 디코더 과부하: 스트림 자리 I-ONLY + 가운데 "I-frame 전용 표시 중". T6 권한 없음: 가운데 안내만.
TEST_F(TileFidelityTest, CenterMessagesFollowCanvas) {
  setConn(Conn::Live);
  emit handle->pipeline()->overloadChanged(true);
  EXPECT_TRUE(tile.states().count(S::T8DecoderOverload));
  EXPECT_EQ(tile.messageText(), QStringLiteral("I-frame 전용 표시 중"));
  emit handle->pipeline()->overloadChanged(false);
  EXPECT_FALSE(tile.states().count(S::T8DecoderOverload));

  tile.setLabel({QStringLiteral("정문 PTZ-01"), {}, false});
  EXPECT_EQ(tile.states(), (std::set<S>{S::T6Forbidden}));
  EXPECT_EQ(tile.messageText(), QStringLiteral("볼 권한 없음"));
  EXPECT_TRUE(tile.messageIcon().isEmpty());
  EXPECT_EQ(tile.streamText(), QStringLiteral("—"));
}

// 아래 오른쪽 칩: "SUB 1920×1080 · 25fps"(캔버스 "SUB 640×360"), 메인이면 "MAIN … · 자동"(T7).
TEST_F(TileFidelityTest, StreamChipText) {
  LiveStatus s;
  s.conn = Conn::Live;
  s.video_size = QSize(1920, 1080);
  s.fps = 25;
  handle->setStatus(s);
  // 아래 왼쪽 OSD = 마지막 화면 시각(서버 표준시 YYYY-MM-DD HH:MM:SS)
  EXPECT_TRUE(QRegularExpression(QStringLiteral("^\\d{4}-\\d\\d-\\d\\d \\d\\d:\\d\\d:\\d\\d$")).match(tile.osdText()).hasMatch())
      << tile.osdText().toStdString();
  EXPECT_EQ(tile.streamText(), QStringLiteral("SUB 1920×1080 · 25fps"));
  s.main_stream = true;
  handle->setStatus(s);
  EXPECT_EQ(tile.streamText(), QStringLiteral("MAIN 1920×1080 · 25fps · 자동"));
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
  tile.flashEvent(QStringLiteral("모션"), wall);
  img = tile.grab().toImage();
  EXPECT_TRUE(close(img.pixelColor(0, 90), vc(u"vevl"))) << img.pixelColor(0, 90).name().toStdString();
  EXPECT_TRUE(close(img.pixelColor(1, 90), vc(u"vevl")));
  EXPECT_FALSE(close(img.pixelColor(2, 90), vc(u"vevl")));
  tile.clearEvent();

  // 잠금(T13): 이름 줄에 자물쇠 아이콘(lock-simple) + "잠김"
  tile.setLocked(true);
  EXPECT_TRUE(tile.states().count(S::T13Locked));
  tile.setLocked(false);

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

// T3 이벤트 테두리는 1Hz 로 10초 깜박인 뒤 유지(켜짐 500 · 꺼짐 500). 움직임 줄이기면 깜박이지 않고
// 처음 10초는 3px, 그 뒤 2px(디자인 시스템 8절 · K9).
TEST_F(TileFidelityTest, EventBorderBlinksOrStaysWithReducedMotion) {
  setConn(Conn::Live);
  EXPECT_FALSE(tile.eventBorderShown());
  tile.flashEvent(QStringLiteral("모션"), wall);
  for (int half = 0; half < 6; ++half) {
    EXPECT_EQ(tile.eventBorderShown(), half % 2 == 0) << half;
    EXPECT_EQ(tile.eventBorderWidth(), TileWidget::kEventBorder);
    mono += int64_t{ui::motion::kBlinkHalfMs} * 1000;
  }
  mono += int64_t{TileWidget::kEventBlinkMs} * 1000;
  EXPECT_TRUE(tile.eventBorderShown());  // 10초 뒤로는 확인할 때까지 유지
  tile.clearEvent();

  setReduceMotion(true);
  tile.flashEvent(QStringLiteral("모션"), wall);
  for (int half = 0; half < 6; ++half) {
    EXPECT_TRUE(tile.eventBorderShown()) << half;  // 깜박이지 않는다
    EXPECT_EQ(tile.eventBorderWidth(), ui::motion::kStaticEmphasis) << half;
    mono += int64_t{ui::motion::kBlinkHalfMs} * 1000;
  }
  mono += int64_t{TileWidget::kEventBlinkMs} * 1000;
  EXPECT_TRUE(tile.eventBorderShown());
  EXPECT_EQ(tile.eventBorderWidth(), TileWidget::kEventBorder);
  EXPECT_TRUE(tile.states().count(S::T3Event));

  // 그린 결과: 줄이기 처음 10초 = 3px vevl
  tile.clearEvent();
  tile.flashEvent(QStringLiteral("모션"), wall);
  tile.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&tile));
  const QImage img = tile.grab().toImage();
  for (int x : {0, 1, 2}) EXPECT_TRUE(close(img.pixelColor(x, 90), vc(u"vevl"))) << x;
}
