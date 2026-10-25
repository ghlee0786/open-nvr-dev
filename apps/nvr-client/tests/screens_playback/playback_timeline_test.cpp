// 재생 화면(S4-10 · S4-11 · S4-12) 타임라인 시험 — 캔버스 Playback.dc.html 의 scales(9단계 · stepMin) · kinds(빈 구간 원인 6종) ·
// 레인 이름 아래 녹화 모드 · 불러오는 중 자리표시 · 재생 위치 숨김, 그리고 화면의 Ctrl+Z 되돌리기 · 서버 전환 중 ·
// S4-14 카드 썸네일(GET /events/{id}/snapshot). 가짜 REST · Media 서버(listen(0)), offscreen.
#include <QAbstractButton>
#include <QBuffer>
#include <QDateTime>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QShortcut>
#include <QSignalSpy>
#include <QTest>
#include <QToolButton>
#include <QWheelEvent>
#include <gtest/gtest.h>

#include "nvrcore/dto.h"
#include "screens/playback/playback_lanes.h"
#include "screens/playback/playback_page.h"
#include "screens/playback/playback_tile.h"
#include "screens/playback/playback_timeline.h"
#include "support/fake_http_server.h"
#include "support/fake_media_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/toast.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::playback;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::FakeMediaServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;

namespace {

const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));
const QDate kToday(2026, 10, 23);
qint64 at(QDate d, int h, int m, int s = 0) { return QDateTime(d, QTime(h, m, s), kSeoul).toMSecsSinceEpoch() * 1000; }
qint64 at(int h, int m) { return at(kToday, h, m); }
const qint64 kNow = at(14, 32);
constexpr qint64 kSec = 1'000'000;

QStringList labels(const QList<nvr::client::timeline::Tick>& ticks) {
  QStringList out;
  for (const auto& t : ticks) out << t.label;
  return out;
}

}  // namespace

// scales — 9단계(24h 12h 6h 4h 1h 30m 10m 5m 1m) · 눈금 간격(stepMin) · 24h 끝 "24:00" · 10분 이하 "HH:MM:SS".
TEST(PlaybackLanes, ScalesAndTicks) {
  QStringList names;
  for (Scale s : allScales()) names << scaleName(s);
  EXPECT_EQ(names, (QStringList{"24h", "12h", "6h", "4h", "1h", "30m", "10m", "5m", "1m"}));
  EXPECT_EQ(scaleSpanUs(Scale::H4), 4 * 3600 * kSec);
  EXPECT_EQ(scaleSpanUs(Scale::M5), 300 * kSec);
  EXPECT_EQ(tickStepUs(Scale::H4), 1800 * kSec);
  EXPECT_EQ(tickStepUs(Scale::M5), 30 * kSec);
  EXPECT_EQ(tickStepUs(Scale::M1), 10 * kSec);
  EXPECT_EQ(zoomed(Scale::H6, true), Scale::H4);
  EXPECT_EQ(zoomed(Scale::M10, true), Scale::M5);
  EXPECT_EQ(zoomed(Scale::H24, false), Scale::H24);
  EXPECT_EQ(zoomed(Scale::M1, true), Scale::M1);

  const qint64 d0 = at(0, 0), d1 = at(kToday.addDays(1), 0, 0);
  const auto day = scaleTicks(visibleWindow(Scale::H24, d0, d1, kNow), Scale::H24, kSeoul);
  ASSERT_EQ(day.size(), 13);
  EXPECT_EQ(day.first().label, QStringLiteral("00:00"));
  EXPECT_EQ(day[7].label, QStringLiteral("14:00"));
  EXPECT_EQ(day.last().label, QStringLiteral("24:00"));
  // 축척 창 = 재생 위치 가운데(캔버스 w0 = now − W/2), 범위 안으로 민다
  const auto w5 = visibleWindow(Scale::M5, d0, d1, kNow);
  EXPECT_EQ(w5.from_us, kNow - 150 * kSec);
  EXPECT_EQ(w5.span(), 300 * kSec);
  EXPECT_EQ(visibleWindow(Scale::H4, d0, d1, at(0, 30)).from_us, d0);
  EXPECT_EQ(labels(scaleTicks(w5, Scale::M5, kSeoul)).first(), QStringLiteral("14:29:30"));
  EXPECT_EQ(labels(scaleTicks(visibleWindow(Scale::H4, d0, d1, kNow), Scale::H4, kSeoul)).first(), QStringLiteral("13:00"));
}

// kinds — 빈 구간 원인: 권한 밖(forbidden) > 녹화(spans) > 다른 노드(elsewhere) > 계획 '-' 스케줄 외 · 'c' 장애 공백 · 'e' 없음.
TEST(PlaybackLanes, SpanKindsFromServer) {
  const qint64 d0 = at(0, 0);
  // 정문 PTZ-01 — 연속 · 08:40~09:08 장애 공백(원인) · 연속
  json a = {{"id", "a"},
            {"spans", {{d0, at(8, 40), 1}, {at(9, 8), kNow, 1}}},
            {"gap_reason", {{at(8, 40), at(9, 8), "연결 끊김 · 네트워크"}}}};
  QList<Span> s = laneSpans(a, d0, kNow, QString(24, QLatin1Char('c')), kToday, kSeoul);
  ASSERT_EQ(s.size(), 3);
  EXPECT_EQ(s[0].kind, SpanKind::Continuous);
  EXPECT_EQ(s[0].e, at(8, 40));
  EXPECT_EQ(s[1].kind, SpanKind::Fail);
  EXPECT_EQ(s[1].why, QStringLiteral("연결 끊김 · 네트워크"));
  EXPECT_EQ(s[2].s, at(9, 8));
  EXPECT_EQ(s[2].e, kNow);

  // 로비 DomeCam1 — 10:10~10:23 다른 노드
  json c = {{"id", "c"},
            {"spans", {{d0, at(10, 10), 1}, {at(10, 23), kNow, 1}}},
            {"elsewhere", {{at(10, 10), at(10, 23), "NODE-B"}}}};
  s = laneSpans(c, d0, kNow, QString(24, QLatin1Char('c')), kToday, kSeoul);
  ASSERT_EQ(s.size(), 3);
  EXPECT_EQ(s[1].kind, SpanKind::Elsewhere);
  EXPECT_EQ(s[1].why, QStringLiteral("NODE-B 가 녹화 · 지금 접근 불가"));

  // 주차 BulletCam6 — 00~06시 권한 밖(녹화가 있어도 권한 밖이 이긴다)
  json d = {{"id", "d"}, {"spans", {{d0, kNow, 1}}}, {"forbidden", {{d0, at(6, 0)}}}};
  s = laneSpans(d, d0, kNow, QString(24, QLatin1Char('c')), kToday, kSeoul);
  ASSERT_EQ(s.size(), 2);
  EXPECT_EQ(s[0].kind, SpanKind::Denied);
  EXPECT_EQ(s[0].e, at(6, 0));
  EXPECT_EQ(s[1].kind, SpanKind::Continuous);

  // BulletCam1 — 스케줄 07:00~(그 전은 스케줄 외), 이벤트 녹화(kind 3)
  json camera = {{"recording", {{"mode", "schedule"}, {"schedule", {{"week", json::array()}}}}}};
  for (int i = 0; i < 7; ++i) camera["recording"]["schedule"]["week"].push_back("-------ccccccccccccccccc");
  EXPECT_EQ(dayPlan(camera, kToday), QStringLiteral("-------ccccccccccccccccc"));
  EXPECT_EQ(recordingModeLabel(camera, kToday), QStringLiteral("스케줄 07:00~"));
  json b = {{"id", "b"}, {"spans", {{at(7, 0), kNow, 3}}}};
  s = laneSpans(b, d0, kNow, dayPlan(camera, kToday), kToday, kSeoul);
  ASSERT_EQ(s.size(), 2);
  EXPECT_EQ(s[0].kind, SpanKind::Schedule);
  EXPECT_EQ(s[0].why, QStringLiteral("녹화 스케줄 밖"));
  EXPECT_EQ(s[1].kind, SpanKind::Event);

  // 이벤트만 녹화하는 카메라 — 빈 곳은 원인 없는 '없음'(막대 없음)
  json ev = {{"id", "e"}, {"spans", {{at(1, 0), at(2, 0), 3}}}};
  s = laneSpans(ev, d0, kNow, QString(24, QLatin1Char('e')), kToday, kSeoul);
  ASSERT_EQ(s.size(), 1);
  EXPECT_EQ(s[0].kind, SpanKind::Event);

  // 녹화 모드 부제
  EXPECT_EQ(recordingModeLabel({{"recording", {{"mode", "continuous"}}}}, kToday), QStringLiteral("연속"));
  EXPECT_EQ(recordingModeLabel({{"recording", {{"mode", "event"}}}}, kToday), QStringLiteral("이벤트"));
  EXPECT_TRUE(recordingModeLabel(json::object(), kToday).isEmpty());

  // 응답 전체 → 요청한 카메라 순서, 응답에 없는 카메라는 빈 레인
  const QList<Lane> lanes = lanesFromTimeline({{"cameras", {a, d}}}, {"d", "a", "zz"}, d0, kNow, kToday, kSeoul,
                                              [](const QString&) { return json{{"recording", {{"mode", "continuous"}}}}; });
  ASSERT_EQ(lanes.size(), 3);
  EXPECT_EQ(lanes[0].camera, QStringLiteral("d"));
  EXPECT_EQ(lanes[0].mode, QStringLiteral("연속"));
  EXPECT_TRUE(lanes[2].spans.isEmpty());
  EXPECT_TRUE(hasRecording(lanes));
  EXPECT_FALSE(hasRecording({lanes[2]}));
  EXPECT_EQ(spanKindName(SpanKind::Fail), QStringLiteral("장애 공백"));
  EXPECT_FALSE(spanKindLabeled(SpanKind::Continuous));
  EXPECT_TRUE(spanKindLabeled(SpanKind::Elsewhere));
}

// 타임라인 위젯 — 불러오는 중이면 재생 위치 · 깃발을 숨기고, 누르면 그 시각, 휠 = 축척(scaleChanged).
TEST(PlaybackTimelineWidget, LoadingPlayheadClickWheel) {
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  PlaybackTimeline tl;
  tl.setTimeZone(kSeoul);
  tl.resize(1000, 10);
  const qint64 d0 = at(0, 0), d1 = at(kToday.addDays(1), 0, 0);
  tl.setRange(d0, d1);
  tl.setLanes({{"a", "정문", "연속", {{d0, kNow, SpanKind::Continuous, {}}}}});
  tl.setFlags({{at(10, 0), "motion", "warning", "a", "ev1"}});
  tl.setPlayhead(kNow);
  EXPECT_EQ(tl.height(), PlaybackTimeline::kRulerHeight + PlaybackTimeline::kLaneHeight + PlaybackTimeline::kBottomPad);
  EXPECT_EQ(tl.objectName(), QStringLiteral("S4-11"));
  EXPECT_TRUE(tl.playheadVisible());
  EXPECT_EQ(tl.clustersForLane(0).size(), 1);
  tl.setLoading(true);
  EXPECT_FALSE(tl.playheadVisible());
  EXPECT_TRUE(tl.clustersForLane(0).isEmpty());
  tl.setLoading(false);
  tl.setPlayheadShown(false);  // 녹화 없는 날
  EXPECT_FALSE(tl.playheadVisible());
  tl.setPlayheadShown(true);
  EXPECT_EQ(tl.ticks().size(), 13);

  QSignalSpy seek(&tl, &PlaybackTimeline::seekRequested);
  const QRect area = tl.laneArea();
  EXPECT_EQ(area.left(), PlaybackTimeline::kLabelWidth);
  EXPECT_EQ(area.width(), 1000 - PlaybackTimeline::kLabelWidth - PlaybackTimeline::kRightPad);
  QTest::mouseClick(&tl, Qt::LeftButton, {}, QPoint(area.left() + area.width() / 2, area.top() + 30));
  ASSERT_EQ(seek.count(), 1);
  EXPECT_NEAR(double(seek.at(0).at(0).toLongLong()), double(at(12, 0)), 120.0 * kSec);

  QSignalSpy scale(&tl, &PlaybackTimeline::scaleChanged);
  QWheelEvent wheel(QPointF(400, 40), QPointF(400, 40), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                    Qt::NoScrollPhase, false);
  QCoreApplication::sendEvent(&tl, &wheel);
  EXPECT_EQ(tl.scale(), Scale::H12);
  EXPECT_EQ(scale.count(), 1);
  EXPECT_EQ(tl.window().span(), 12 * 3600 * kSec);
}

namespace {

class PlaybackScreenStates : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    ASSERT_TRUE(media_.listen());
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "a"}, {"name", "정문"}, {"effective_perms", nvr::perm::ALL},
                                               {"recording", {{"mode", "continuous"}}}},
                                              {{"id", "b"}, {"name", "로비"}, {"effective_perms", nvr::perm::ALL}}}));
    });
    http_.route("GET", "/api/v1/recordings/timeline", [this](const FakeHttpServer::Request& r) {
      ++timeline_calls_;
      const qint64 from = r.query.queryItemValue("from").toLongLong();
      json cams = json::array();
      for (const QString& c : r.query.queryItemValue("cameras").split(',')) {
        json cam = {{"id", c.toStdString()},
                    {"spans", json::array({{from, from + 3600 * kSec, 1}, {from + 7200 * kSec, kNow, 1}})},
                    {"events", json::array()}};
        if (c == "a") {
          cam["events"].push_back({from + 600 * kSec, "motion", "ev1", 2});
          cam["forbidden"] = json::array({{from + 3600 * kSec, from + 5400 * kSec}});
        }
        if (c == "b") cam["events"].push_back({from + 1800 * kSec, "intrusion", "ev2", 3});
        cams.push_back(cam);
      }
      return Response::json(200, {{"cameras", cams}});
    });
    rest_.setBaseUrl(http_.url());
    PlaybackPage::Deps d;
    d.rest = &rest_;
    d.zone = kSeoul;
    d.now = [] { return kNow; };
    d.endpoint = [this](const QString&, PlaybackEngine::EndpointDone done) {
      net::MediaEndpoint ep;
      ep.host = QStringLiteral("127.0.0.1");
      ep.port = media_.port();
      ep.token = QStringLiteral("tok");
      done(ep, {});
    };
    page_ = std::make_unique<PlaybackPage>(d);
    page_->resize(1440, 828);
  }

  template <class T = QWidget>
  T* find(const QString& name) const {
    return page_->findChild<T*>(name);
  }

  void openAB() {
    page_->refreshCameras();
    page_->openAt({QStringLiteral("a"), QStringLiteral("b")}, at(10, 0));
    ASSERT_TRUE(waitFor([&] {
      return page_->flags().size() == 2 && !page_->timeline()->lanes().isEmpty() &&
             page_->timeline()->lanes()[0].mode == QStringLiteral("연속");  // QLatin1String 은 UTF-8 한글을 깨뜨린다
    })) << "flags=" << page_->flags().size() << " lanes=" << page_->timeline()->lanes().size()
        << " mode=" << (page_->timeline()->lanes().isEmpty() ? std::string("-") : page_->timeline()->lanes()[0].mode.toStdString())
        << " note=" << noteState().toStdString() << " calls=" << timeline_calls_;
  }

  QString noteState() const { return find("S4-11-note")->property("screenState").toString(); }

  FakeHttpServer http_;
  FakeMediaServer media_;
  net::RestClient rest_;
  int timeline_calls_ = 0;
  std::unique_ptr<PlaybackPage> page_;
};

}  // namespace

// 서버 응답의 forbidden → 레인 '권한 밖' 막대 · 카메라 녹화 모드 → 레인 이름 아래 부제. 불러오는 동안 타임라인 자리표시.
TEST_F(PlaybackScreenStates, LanesShowReasonsAndMode) {
  page_->refreshCameras();
  page_->openAt({QStringLiteral("a"), QStringLiteral("b")}, at(10, 0));
  EXPECT_TRUE(page_->timeline()->loading());  // 캔버스 view=loading — 12px 회색 자리 · 재생 위치 없음
  EXPECT_FALSE(page_->timeline()->playheadVisible());
  ASSERT_TRUE(waitFor([&] { return page_->timeline()->lanes().size() == 2 && page_->timeline()->lanes()[0].mode == "연속"; }));
  EXPECT_FALSE(page_->timeline()->loading());
  const Lane& a = page_->timeline()->lanes()[0];
  QList<SpanKind> kinds;
  for (const Span& s : a.spans) kinds << s.kind;
  EXPECT_EQ(kinds, (QList<SpanKind>{SpanKind::Continuous, SpanKind::Denied, SpanKind::Fail, SpanKind::Continuous}));
  EXPECT_TRUE(page_->timeline()->lanes()[1].mode.isEmpty());  // 녹화 설정을 모르면 부제 없음
  EXPECT_TRUE(page_->timeline()->playheadVisible());
}

// Ctrl+Z — 10초 안의 레이아웃 바꾸기(채운 칸 바꾸기)를 토스트 [되돌리기] 와 같이 되돌린다. 없으면 알림.
TEST_F(PlaybackScreenStates, CtrlZUndoesLayoutChange) {
  QSignalSpy notice(page_.get(), &PlaybackPage::notice);
  page_->show();
  openAB();
  auto* key = page_->findChild<QShortcut*>(QStringLiteral("S4-key-undo"));
  ASSERT_NE(key, nullptr);
  EXPECT_EQ(key->key(), QKeySequence(QStringLiteral("Ctrl+Z")));
  ASSERT_NE(page_->findChild<QShortcut*>(QStringLiteral("S4-key-snapshot")), nullptr);
  ASSERT_NE(page_->findChild<QShortcut*>(QStringLiteral("S4-key-zoom")), nullptr);
  EXPECT_FALSE(page_->undoLayout());
  emit page_->tile(0)->cameraDropped(0, {QStringLiteral("b9")});
  EXPECT_EQ(page_->engine()->cameras(), (QStringList{QStringLiteral("b9"), QStringLiteral("b")}));
  emit key->activated();
  EXPECT_EQ(page_->engine()->cameras(), (QStringList{QStringLiteral("a"), QStringLiteral("b")}));
  for (ui::kit::Toast* t : page_->findChildren<ui::kit::Toast*>()) EXPECT_TRUE(t->isDismissed());
  const int before = notice.count();
  emit key->activated();  // 되돌릴 것이 없다
  ASSERT_EQ(notice.count(), before + 1);
  EXPECT_EQ(notice.last().at(0).toString(), QStringLiteral("되돌릴 레이아웃 변경이 없습니다"));
}

// 서버 전환 중 — 타일 "⟳ 서버 전환 중 · 정지 화면" · 저장 동작 잠금(툴팁) · 타임라인 알림. 끝나면 다시 부른다.
TEST_F(PlaybackScreenStates, ServerSwitching) {
  openAB();
  const int calls = timeline_calls_;
  page_->setServerSwitching(true);
  EXPECT_TRUE(page_->serverSwitching());
  EXPECT_EQ(page_->tile(0)->centerText(), QStringLiteral("⟳ 서버 전환 중 · 정지 화면"));
  EXPECT_EQ(noteState(), QStringLiteral("switching"));
  for (const char* id : {"S4-05-export", "S4-05-snapshot", "S4-05-bookmark"}) {
    auto* b = find(QString::fromLatin1(id));
    EXPECT_FALSE(b->isEnabled()) << id;
    EXPECT_EQ(b->toolTip(), QStringLiteral("서버 전환 중 — 전환되면 다시 누릅니다")) << id;
  }
  page_->loadDay();  // 전환 중에는 부르지 않는다
  EXPECT_EQ(noteState(), QStringLiteral("switching"));
  page_->setServerSwitching(false);
  ASSERT_TRUE(waitFor([&] { return noteState() == QLatin1String("ready"); }));
  EXPECT_EQ(timeline_calls_, calls + 1);
  EXPECT_NE(page_->tile(0)->centerText(), QStringLiteral("⟳ 서버 전환 중 · 정지 화면"));
  EXPECT_TRUE(find("S4-05-export")->isEnabled());
}

// S4-14 카드 썸네일 — 있으면 그림, 서버에 없으면(404) 자리표시 + 서버 준비 중 툴팁 · 더 묻지 않는다.
TEST_F(PlaybackScreenStates, EventThumbnails) {
  QImage img(160, 90, QImage::Format_RGB32);
  img.fill(Qt::darkGreen);
  QByteArray png;
  QBuffer buf(&png);
  buf.open(QIODevice::WriteOnly);
  img.save(&buf, "PNG");  // 계약은 JPEG — 시험은 이미지 플러그인 없이 읽히는 PNG(받는 쪽은 형식을 가리지 않는다)
  http_.route("GET", "/api/v1/events/ev1/snapshot", [png](const auto&) {
    Response r;
    r.status = 200;
    r.headers.push_back({"Content-Type", "image/jpeg"});
    r.body = png;
    return r;
  });
  openAB();
  ASSERT_TRUE(waitFor([&] { return page_->hasThumb(QStringLiteral("ev1")); }));
  EXPECT_FALSE(page_->hasThumb(QStringLiteral("ev2")));
  auto* list = find<QListWidget>("S4-14-list");
  bool loaded = false, pending = false;
  ASSERT_TRUE(waitFor([&] {
    loaded = pending = false;
    for (int i = 0; i < list->count(); ++i) {
      auto* thumb = list->itemWidget(list->item(i))->findChild<QLabel*>(QStringLiteral("S4-14-thumb"));
      if (thumb->property("loaded").toBool()) loaded = true;
      else if (thumb->toolTip().contains(QStringLiteral("서버 준비 중"))) pending = true;
    }
    return loaded && pending;
  }));
  const qsizetype asked = http_.requests("GET", "/api/v1/events/ev2/snapshot").size();
  EXPECT_EQ(asked, 1);
  page_->loadDay();  // 다시 그려도 서버 준비 중이면 더 묻지 않는다
  ASSERT_TRUE(waitFor([&] { return noteState() == QLatin1String("ready"); }));
  EXPECT_EQ(http_.requests("GET", "/api/v1/events/ev2/snapshot").size(), asked);
  EXPECT_EQ(http_.requests("GET", "/api/v1/events/ev1/snapshot").size(), 1);  // 받은 것은 다시 받지 않는다
}
