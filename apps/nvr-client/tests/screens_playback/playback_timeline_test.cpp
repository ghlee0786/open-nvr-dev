// 재생 화면(S4-10 · S4-11 · S4-12) 타임라인 시험 — 캔버스 Playback.dc.html 의 scales(9단계 · stepMin) · kinds(빈 구간 원인 6종) ·
// 레인 이름 아래 녹화 모드 · 불러오는 중 자리표시 · 재생 위치 숨김, 그리고 화면의 Ctrl+Z 되돌리기 · 서버 전환 중 ·
// S4-14 카드 썸네일(GET /events/{id}/snapshot). 가짜 REST · Media 서버(listen(0)), offscreen.
#include <QAbstractButton>
#include <QApplication>
#include <QBuffer>
#include <QGraphicsOpacityEffect>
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
// U-046 시연 결함 3: 카메라를 15:00 에 등록 — 그 앞(00:00~15:00)이 장애 공백 빗금으로 덮여 몇 분짜리 녹화가 묻혔다.
// 서버 recording_since_us(가장 이른 녹화 시작) 앞은 '없음'(장애 아님). 필드가 없거나 null 이면 지금처럼 장애 공백.
// 24h 에서도 녹화 막대는 최소 3px(장애 · 스케줄 등 빈 구간 원인은 1px 그대로).
TEST(PlaybackLanes, BeforeRecordingSinceIsNotAFailure) {
  const qint64 d0 = at(0, 0), d1 = at(kToday.addDays(1), 0, 0);
  const QString plan(24, QLatin1Char('c'));
  json cam = {{"id", "a"}, {"spans", {{at(15, 0), at(15, 5), 1}}}, {"recording_since_us", at(15, 0)}};
  QList<Span> s = laneSpans(cam, d0, d1, plan, kToday, kSeoul);
  ASSERT_FALSE(s.isEmpty());
  EXPECT_EQ(s[0].kind, SpanKind::Continuous);  // 첫 구간이 곧 녹화 — 그 앞은 그리지 않는다
  EXPECT_EQ(s[0].s, at(15, 0));
  EXPECT_EQ(s.back().kind, SpanKind::Fail);  // 녹화가 끊긴 뒤는 그대로 장애 공백
  EXPECT_EQ(s.back().s, at(15, 5));
  json absent = cam, null_since = cam;
  absent.erase("recording_since_us");      // 옛 서버
  null_since["recording_since_us"] = nullptr;  // 녹화가 한 번도 없음 — 등록 전인지 장애인지 모른다
  for (const json& old : {absent, null_since}) {
    s = laneSpans(old, d0, d1, plan, kToday, kSeoul);
    ASSERT_FALSE(s.isEmpty());
    EXPECT_EQ(s[0].kind, SpanKind::Fail);  // 모르면 지금처럼
    EXPECT_EQ(s[0].s, d0);
  }
  EXPECT_EQ(minBarWidth(SpanKind::Continuous), 3.0);
  EXPECT_EQ(minBarWidth(SpanKind::Event), 3.0);
  EXPECT_EQ(minBarWidth(SpanKind::Fail), 1.0);
}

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
  EXPECT_EQ(area.width(), 1000 - PlaybackTimeline::kLabelWidth - PlaybackTimeline::laneRightPad());
  // 끝 눈금 글 "24:00"(왼쪽 4 + 글 폭)이 레인 오른쪽 여백 안에 들어간다 — 글을 빼지 않는다
  EXPECT_GT(PlaybackTimeline::laneRightPad(), PlaybackTimeline::kRightPad);
  EXPECT_LE(area.right() + 1 + PlaybackTimeline::laneRightPad(), tl.width());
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

// Ctrl+Z · Z · S — 화면 안 단축키(WidgetWithChildrenShortcut)를 실제 키 입력으로 누른다. 포커스가 화면 안에 있을 때만 닿는다.
// Ctrl+Z 는 10초 안의 레이아웃 바꾸기(채운 칸 바꾸기)를 토스트 [되돌리기] 와 같이 되돌린다. 없으면 알림.
TEST_F(PlaybackScreenStates, CtrlZUndoesLayoutChange) {
  QSignalSpy notice(page_.get(), &PlaybackPage::notice);
  page_->show();
  page_->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(page_.get()));
  openAB();
  auto* key = page_->findChild<QShortcut*>(QStringLiteral("S4-key-undo"));
  ASSERT_NE(key, nullptr);
  EXPECT_EQ(key->key(), QKeySequence(QStringLiteral("Ctrl+Z")));
  EXPECT_EQ(key->context(), Qt::WidgetWithChildrenShortcut);
  EXPECT_FALSE(page_->undoLayout());
  // 키는 화면 안 위젯(카메라 목록)에 포커스가 있을 때 누른다
  QWidget* focus = find("S4-06-list");
  focus->setFocus();
  ASSERT_TRUE(waitFor([&] { return QApplication::focusWidget() == focus; }));

  // Z — 고른 타일 디지털 줌 1 → 2
  ASSERT_EQ(page_->tile(0)->zoom(), 1);
  QTest::keyClick(focus, Qt::Key_Z);
  EXPECT_EQ(page_->tile(0)->zoom(), 2);
  // S — 스냅샷 허가 요청(POST /snapshots/save)
  const auto snaps = http_.requests("POST", "/api/v1/snapshots/save").size();
  QTest::keyClick(focus, Qt::Key_S);
  ASSERT_TRUE(waitFor([&] { return http_.requests("POST", "/api/v1/snapshots/save").size() == snaps + 1; }));

  emit page_->tile(0)->cameraDropped(0, {QStringLiteral("b9")});
  EXPECT_EQ(page_->engine()->cameras(), (QStringList{QStringLiteral("b9"), QStringLiteral("b")}));
  focus->setFocus();
  QTest::keyClick(focus, Qt::Key_Z, Qt::ControlModifier);
  EXPECT_EQ(page_->engine()->cameras(), (QStringList{QStringLiteral("a"), QStringLiteral("b")}));
  for (ui::kit::Toast* t : page_->findChildren<ui::kit::Toast*>()) EXPECT_TRUE(t->isDismissed());
  const int before = notice.count();
  QTest::keyClick(focus, Qt::Key_Z, Qt::ControlModifier);  // 되돌릴 것이 없다
  ASSERT_EQ(notice.count(), before + 1);
  EXPECT_EQ(notice.last().at(0).toString(), QStringLiteral("되돌릴 레이아웃 변경이 없습니다"));

  // 포커스가 화면 밖(다른 창)에 있으면 화면 단축키가 닿지 않는다(문맥 WidgetWithChildrenShortcut)
  QWidget other;
  other.setFocusPolicy(Qt::StrongFocus);
  other.show();
  other.activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(&other));
  other.setFocus();
  const int zoom = page_->tile(0)->zoom();
  QTest::keyClick(&other, Qt::Key_Z);
  EXPECT_EQ(page_->tile(0)->zoom(), zoom);
}

// 서버 전환 중 — 타일 "서버 전환 중 · 정지 화면"(글꼴 글리프 없이 아이콘) · 저장 동작 잠금(툴팁) · 타임라인 알림.
// 끝나면 다시 부른다.
TEST_F(PlaybackScreenStates, ServerSwitching) {
  openAB();
  const int calls = timeline_calls_;
  page_->setServerSwitching(true);
  EXPECT_TRUE(page_->serverSwitching());
  EXPECT_EQ(page_->tile(0)->centerText(), QStringLiteral("서버 전환 중 · 정지 화면"));
  EXPECT_EQ(page_->tile(0)->centerIcon(), QStringLiteral("arrows-clockwise"));  // 상태 표시에 글꼴 글리프 0개
  EXPECT_FALSE(page_->tile(0)->centerText().contains(QChar(0x27F3)));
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
  EXPECT_NE(page_->tile(0)->centerText(), QStringLiteral("서버 전환 중 · 정지 화면"));
  EXPECT_TRUE(page_->tile(0)->centerIcon().isEmpty());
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

// S4-14 썸네일 — 서버의 '이 이벤트만 스냅샷 없음' 404(details.reason no_snapshot, nvr-server api/routes_event_get.cpp:44 ·
// 오류 형식 nvrcore dto.cpp errorJson)는 그 카드만 '없음'이다. 화면 전체를 서버 준비 중으로 멈추지 않아 다른 썸네일은 계속 받는다.
TEST_F(PlaybackScreenStates, NoSnapshotOnlyMarksThatItem) {
  QImage img(160, 90, QImage::Format_RGB32);
  img.fill(Qt::darkGreen);
  QByteArray png;
  QBuffer buf(&png);
  buf.open(QIODevice::WriteOnly);
  img.save(&buf, "PNG");
  auto ev1_ok = std::make_shared<bool>(false);
  http_.route("GET", "/api/v1/events/ev1/snapshot", [png, ev1_ok](const auto&) {
    if (!*ev1_ok) return Response::error(500, QStringLiteral("internal"), QStringLiteral("잠시 실패"));  // 다음에 다시 묻는다
    Response r;
    r.status = 200;
    r.headers.push_back({"Content-Type", "image/jpeg"});
    r.body = png;
    return r;
  });
  http_.route("GET", "/api/v1/events/ev2/snapshot", [](const auto&) {
    return Response::json(404, nvr::dto::errorJson("not_found", "이 이벤트의 스냅샷이 없다", {{"reason", "no_snapshot"}}));
  });
  openAB();
  auto* list = find<QListWidget>("S4-14-list");
  auto thumbOf = [&](const QString& id) -> QLabel* {
    for (int i = 0; i < list->count(); ++i) {
      auto* thumb = list->itemWidget(list->item(i))->findChild<QLabel*>(QStringLiteral("S4-14-thumb"));
      if (thumb && thumb->property("eventId").toString() == id) return thumb;
    }
    return nullptr;
  };
  ASSERT_TRUE(waitFor([&] {
    QLabel* a = thumbOf(QStringLiteral("ev1"));
    QLabel* b = thumbOf(QStringLiteral("ev2"));
    return a && b && a->toolTip().contains(QStringLiteral("받지 못했습니다")) && !b->toolTip().isEmpty();
  }));
  EXPECT_EQ(thumbOf(QStringLiteral("ev2"))->toolTip(), QStringLiteral("이 이벤트의 스냅샷이 없습니다"));
  EXPECT_FALSE(thumbOf(QStringLiteral("ev2"))->toolTip().contains(QStringLiteral("서버 준비 중")));

  // 다시 그리면 ev1 은 다시 묻고 받는다(서버 준비 중으로 멈추지 않았다) · ev2 는 없다고 들었으니 다시 묻지 않는다
  *ev1_ok = true;
  page_->loadDay();
  ASSERT_TRUE(waitFor([&] { return page_->hasThumb(QStringLiteral("ev1")); }));
  EXPECT_EQ(http_.requests("GET", "/api/v1/events/ev1/snapshot").size(), 2);
  EXPECT_EQ(http_.requests("GET", "/api/v1/events/ev2/snapshot").size(), 1);
  EXPECT_FALSE(page_->hasThumb(QStringLiteral("ev2")));
}

// 오류 = 원인 + 다시 시도, 직전 값 흐리게 유지(공통 규칙) — 같은 날을 다시 부르다 500 이 나면 직전 레인 · 깃발 · 카드를 흐리게
// 남긴다. 다시 시도가 되면 흐림을 푼다. 다른 날에서 난 오류는 그 날 것처럼 보이지 않게 직전 값을 되살리지 않는다.
TEST_F(PlaybackScreenStates, ErrorKeepsLastValuesDimmed) {
  openAB();
  const QList<Lane> before = page_->timeline()->lanes();
  ASSERT_EQ(before.size(), 2);
  ASSERT_FALSE(before[0].spans.isEmpty());
  auto* cards = find<QListWidget>("S4-14-list");
  ASSERT_EQ(cards->count(), 2);
  EXPECT_FALSE(page_->stale());

  bool fail = true;
  http_.route("GET", "/api/v1/recordings/timeline", [&fail, this](const FakeHttpServer::Request& r) {
    ++timeline_calls_;
    if (fail) return Response::error(500, QStringLiteral("internal"), QStringLiteral("색인 오류"));
    const qint64 from = r.query.queryItemValue("from").toLongLong();
    json cams = json::array();
    for (const QString& c : r.query.queryItemValue("cameras").split(','))
      cams.push_back({{"id", c.toStdString()}, {"spans", json::array({{from, from + 3600 * kSec, 1}})}, {"events", json::array()}});
    return Response::json(200, {{"cameras", cams}});
  });
  page_->loadDay();
  ASSERT_TRUE(waitFor([&] { return noteState() == QLatin1String("error"); }));
  EXPECT_TRUE(find<QLabel>("S4-11-note-text")->text().contains(QStringLiteral("색인 오류")));  // 원인
  EXPECT_FALSE(find("S4-11-retry")->isHidden());                                                 // 다시 시도
  // 직전 값 — 레인 막대 · 깃발 · 카드가 그대로, 흐리게
  ASSERT_EQ(page_->timeline()->lanes().size(), 2);
  EXPECT_EQ(page_->timeline()->lanes()[0].spans.size(), before[0].spans.size());
  EXPECT_EQ(page_->flags().size(), 2);
  EXPECT_EQ(cards->count(), 2);
  EXPECT_TRUE(page_->stale());
  EXPECT_TRUE(page_->timeline()->stale());
  auto* effect = qobject_cast<QGraphicsOpacityEffect*>(cards->graphicsEffect());
  ASSERT_NE(effect, nullptr);
  EXPECT_TRUE(effect->isEnabled());
  EXPECT_LT(effect->opacity(), 1.0);

  // 다시 시도 → 새 값, 흐림 풀림
  fail = false;
  find<QPushButton>("S4-11-retry")->click();
  ASSERT_TRUE(waitFor([&] { return noteState() == QLatin1String("ready"); }));
  EXPECT_FALSE(page_->stale());
  EXPECT_FALSE(effect->isEnabled());
  EXPECT_EQ(page_->flags().size(), 0);

  // 다른 날에서 난 오류 — 직전(다른 날) 값을 되살리지 않는다(레인 자리만)
  fail = true;
  page_->setDay(kToday.addDays(-1));
  ASSERT_TRUE(waitFor([&] { return noteState() == QLatin1String("error"); }));
  EXPECT_FALSE(page_->stale());
  for (const Lane& l : page_->timeline()->lanes()) EXPECT_TRUE(l.spans.isEmpty());
}

// 저장 실패 = 변경 유지 + 다시 시도 · 버리기(공통 규칙). 북마크 POST 500 → 띠 "북마크 저장 실패 · 원인" + [다시 시도] · [버리기],
// 다시 시도는 같은 값(카메라 · 시각)으로 다시 보내고, 버리기는 보내지 않고 표시를 지운다.
TEST_F(PlaybackScreenStates, SaveFailedRetryAndDiscard) {
  QSignalSpy notice(page_.get(), &PlaybackPage::notice);
  int status = 500;
  json posted = json::array();
  http_.route("POST", "/api/v1/bookmarks", [&](const FakeHttpServer::Request& r) {
    posted.push_back(r.json());
    if (status != 201) return Response::error(status, QStringLiteral("internal"), QStringLiteral("디스크 가득 참"));
    return Response::json(201, {{"id", "bm1"}});
  });
  http_.route("GET", "/api/v1/bookmarks", [](const auto&) { return Response::json(200, {{"bookmarks", json::array()}}); });
  page_->show();
  openAB();
  auto* bar = find("S4-05-savefail");
  auto* mark = find("S4-05-bookmark");
  ASSERT_NE(bar, nullptr);
  EXPECT_TRUE(bar->isHidden());

  page_->addBookmark(QStringLiteral("a"), at(10, 5), at(10, 6));
  ASSERT_TRUE(waitFor([&] { return page_->saveFailed(); }));
  EXPECT_FALSE(bar->isHidden());
  EXPECT_EQ(mark->property("screenState").toString(), QStringLiteral("save_failed"));
  EXPECT_EQ(find<QLabel>("S4-05-savefail-text")->text(), QStringLiteral("북마크 저장 실패 · 디스크 가득 참"));
  EXPECT_TRUE(mark->toolTip().contains(QStringLiteral("[다시 시도] · [버리기]")));
  for (ui::kit::Toast* t : page_->findChildren<ui::kit::Toast*>()) EXPECT_TRUE(t->isDismissed());  // 오류는 토스트 금지

  // 다시 시도 — 같은 값으로 다시 보낸다, 이번엔 저장됨 → 띠 · 단추 표시가 지워진다
  status = 201;
  find<QPushButton>("S4-05-savefail-retry")->click();
  ASSERT_TRUE(waitFor([&] { return posted.size() == 2 && !page_->saveFailed(); }));
  EXPECT_EQ(posted[1], posted[0]);
  EXPECT_EQ(posted[1], (json{{"camera", "a"}, {"at_us", at(10, 5)}, {"end_us", at(10, 6)}}));
  ASSERT_TRUE(waitFor([&] { return bar->isHidden(); }));
  EXPECT_TRUE(mark->property("screenState").toString().isEmpty());

  // 또 실패 → 버리기 — 보내지 않고 표시만 지운다
  status = 500;
  page_->addBookmark(QStringLiteral("b"), at(11, 0));
  ASSERT_TRUE(waitFor([&] { return page_->saveFailed(); }));
  const size_t sent = posted.size();
  find<QPushButton>("S4-05-savefail-discard")->click();
  EXPECT_FALSE(page_->saveFailed());
  EXPECT_TRUE(bar->isHidden());
  EXPECT_TRUE(mark->property("screenState").toString().isEmpty());
  EXPECT_EQ(notice.last().at(0).toString(), QStringLiteral("북마크 저장을 버렸습니다"));
  QCoreApplication::processEvents();
  EXPECT_EQ(posted.size(), sent);
}

// setTheme(AppBar) — 화면은 themeChanged 에 아이콘 · 시각 글 · 카드 · 레인을 다시 칠한다(라이트 ↔ 다크).
TEST_F(PlaybackScreenStates, ThemeChangeRepaints) {
  page_->show();
  openAB();
  auto iconImage = [&](const char* id) {
    auto* b = find<QAbstractButton>(QString::fromLatin1(id));
    return b->icon().pixmap(QSize(16, 16)).toImage();
  };
  auto& theme = ui::ThemeManager::instance();
  const QImage toggleDark = iconImage("S4-08-toggle"), eventPrevDark = iconImage("S4-08-eventPrev");
  const QImage laneDark = page_->timeline()->grab().toImage();
  const QString darkTx = theme.color(QStringLiteral("tx")).name();
  EXPECT_TRUE(find<QLabel>("S4-03-text")->text().contains(darkTx));

  theme.setTheme(ui::Theme::Light);
  const QString lightTx = theme.color(QStringLiteral("tx")).name();
  ASSERT_NE(lightTx, darkTx);
  EXPECT_TRUE(find<QLabel>("S4-03-text")->text().contains(lightTx));  // 지금 시각 글
  EXPECT_NE(iconImage("S4-08-eventPrev"), eventPrevDark);             // 보조 단추 아이콘(tx)
  EXPECT_NE(iconImage("S4-08-toggle"), toggleDark);                   // 주 단추 아이콘(inv)
  EXPECT_NE(page_->timeline()->grab().toImage(), laneDark);          // 레인(pn · lane 토큰)
  auto* cards = find<QListWidget>("S4-14-list");
  ASSERT_EQ(cards->count(), 2);                                       // 카드는 다시 만든다(고른 카드 유지)
  theme.setTheme(ui::Theme::Dark);
  EXPECT_TRUE(find<QLabel>("S4-03-text")->text().contains(darkTx));
}
