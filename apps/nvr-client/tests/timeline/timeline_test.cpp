// 타임라인 시험 — 배율별 눈금 · 시각↔픽셀 변환 · 깃발 묶음 · 구간 선택 · 재생 헤드 끌기 · 경계 · 서버 응답 변환
// · RecordingIndexClient 판정(200 · 404 · 403 · 연결 실패)
#include <optional>

#include <QApplication>
#include <QDateTime>
#include <QTest>
#include <QToolButton>
#include <QWheelEvent>
#include <gtest/gtest.h>

#include "net/rest_client.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "timeline/recording_index.h"
#include "timeline/timeline_model.h"
#include "timeline/timeline_widget.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::timeline;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;

namespace {

constexpr qint64 kSec = 1'000'000, kMin = 60 * kSec, kHour = 60 * kMin;
const QTimeZone kKst(9 * 3600);

// 2026-10-23 00:00 KST(UTC μs)
qint64 dayStart() {
  return QDateTime(QDate(2026, 10, 23), QTime(0, 0), kKst).toMSecsSinceEpoch() * 1000;
}
qint64 at(int h, int m, int s = 0) { return dayStart() + h * kHour + m * kMin + s * kSec; }

class TimelineTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  }
};

// 레인 영역 폭이 1000px 이 되게 띄운 위젯
struct Fixture {
  TimelineWidget w;
  Fixture() {
    w.setTimeZone(kKst);
    w.setRange(dayStart(), dayStart() + 24 * kHour);
    w.setLanes({{QStringLiteral("cam1"), {{at(0, 0), at(14, 0), SpanKind::Continuous}}, QStringLiteral("정문")},
                {QStringLiteral("cam2"), {}, {}}});
    w.resize(TimelineWidget::kLabelWidth + 1000 + TimelineWidget::kRightPad, 200);
    w.show();
    EXPECT_TRUE(QTest::qWaitForWindowExposed(&w));
    EXPECT_EQ(w.laneArea().width(), 1000);
  }
  QWidget* canvas() { return w.canvas(); }
  int laneY(int lane) const { return TimelineWidget::kRulerHeight + lane * TimelineWidget::kLaneHeight + 33; }  // 깃발 줄 아래
  QPoint pt(qint64 t, int y) const { return QPoint(int(std::lround(w.xForTime(t))), y); }
};

}  // namespace

TEST_F(TimelineTest, ScaleTableAndZoomOrder) {
  const QStringList names = {"24h", "12h", "6h", "1h", "30m", "10m", "1m"};
  const QList<qint64> spans = {24 * kHour, 12 * kHour, 6 * kHour, kHour, 30 * kMin, 10 * kMin, kMin};
  const QList<qint64> steps = {2 * kHour, kHour, 30 * kMin, 5 * kMin, 5 * kMin, kMin, 10 * kSec};
  const auto all = allScales();
  ASSERT_EQ(all.size(), 7);
  for (int i = 0; i < all.size(); ++i) {
    EXPECT_EQ(scaleName(all[i]), names[i]);
    EXPECT_EQ(scaleSpanUs(all[i]), spans[i]);
    EXPECT_EQ(tickStepUs(all[i]), steps[i]);
  }
  EXPECT_EQ(zoomed(Scale::H24, true), Scale::H12);
  EXPECT_EQ(zoomed(Scale::H24, false), Scale::H24);  // 끝에서는 그대로
  EXPECT_EQ(zoomed(Scale::M1, true), Scale::M1);
  EXPECT_EQ(zoomed(Scale::M10, false), Scale::M30);
}

TEST_F(TimelineTest, TicksPerScaleFollowLocalTimeAndFormat) {
  const qint64 from = dayStart(), to = from + 24 * kHour, ph = at(14, 32, 7);
  // 24h: 0~24시 전체 · 2시간 간격 · "HH:MM"
  auto t = ticks(visibleWindow(Scale::H24, from, to, ph), Scale::H24, kKst);
  ASSERT_EQ(t.size(), 13);
  EXPECT_EQ(t.first().label, "00:00");
  EXPECT_EQ(t[1].label, "02:00");
  EXPECT_EQ(t.last().label, "00:00");  // 다음 날 0시(끝 포함)
  EXPECT_EQ(t.first().at_us, from);

  // 1h: 재생 위치 가운데(14:02:07~15:02:07) · 5분 간격 · 첫 눈금은 14:05
  const Window h1 = visibleWindow(Scale::H1, from, to, ph);
  EXPECT_EQ(h1.from_us, at(14, 2, 7));
  t = ticks(h1, Scale::H1, kKst);
  ASSERT_EQ(t.size(), 12);
  EXPECT_EQ(t.first().label, "14:05");
  EXPECT_EQ(t.last().label, "15:00");

  // 30m 는 아직 "HH:MM", 10m 부터 "HH:MM:SS"
  EXPECT_EQ(ticks(visibleWindow(Scale::M30, from, to, ph), Scale::M30, kKst).first().label, "14:20");
  t = ticks(visibleWindow(Scale::M10, from, to, ph), Scale::M10, kKst);
  ASSERT_EQ(t.size(), 10);
  EXPECT_EQ(t.first().label, "14:28:00");
  // 1m: 10초 간격 · 14:31:37~14:32:37
  t = ticks(visibleWindow(Scale::M1, from, to, ph), Scale::M1, kKst);
  ASSERT_EQ(t.size(), 6);
  EXPECT_EQ(t.first().label, "14:31:40");
  EXPECT_EQ(t.last().label, "14:32:30");
  for (int i = 1; i < t.size(); ++i) EXPECT_EQ(t[i].at_us - t[i - 1].at_us, 10 * kSec);
  // 12h · 6h 간격
  t = ticks(visibleWindow(Scale::H12, from, to, ph), Scale::H12, kKst);
  EXPECT_EQ(t[1].at_us - t[0].at_us, kHour);
  t = ticks(visibleWindow(Scale::H6, from, to, ph), Scale::H6, kKst);
  EXPECT_EQ(t.first().label, "12:00");  // 11:32:07~17:32:07
  EXPECT_EQ(t[1].at_us - t[0].at_us, 30 * kMin);
}

TEST_F(TimelineTest, WindowClampsAtRangeEdges) {
  const qint64 from = dayStart(), to = from + 24 * kHour;
  // 0시 근처 → 범위 시작에 붙는다 · 24시 근처 → 끝에 붙는다
  EXPECT_EQ(visibleWindow(Scale::H1, from, to, at(0, 10)).from_us, from);
  EXPECT_EQ(visibleWindow(Scale::H1, from, to, at(23, 50)).to_us, to);
  // 범위 밖 재생 위치 → 범위 가운데
  const Window mid = visibleWindow(Scale::H1, from, to, from - kHour);
  EXPECT_EQ(mid.from_us, at(11, 30));
  // 범위보다 넓은 배율 · 빈 범위
  const Window narrow = visibleWindow(Scale::H24, at(10, 0), at(11, 0), at(10, 30));
  EXPECT_EQ(narrow.from_us, at(10, 0));
  EXPECT_EQ(narrow.to_us, at(11, 0));
  EXPECT_EQ(visibleWindow(Scale::H1, from, from, from).span(), 0);
}

TEST_F(TimelineTest, TimeToPixelRoundTrip) {
  const Window w{dayStart(), dayStart() + 24 * kHour};
  EXPECT_DOUBLE_EQ(timeToX(w.from_us, w, 140, 1000), 140);
  EXPECT_DOUBLE_EQ(timeToX(w.to_us, w, 140, 1000), 1140);
  EXPECT_DOUBLE_EQ(timeToX(at(12, 0), w, 140, 1000), 640);
  EXPECT_EQ(xToTime(640, w, 140, 1000), at(12, 0));
  EXPECT_EQ(xToTime(140, w, 140, 1000), w.from_us);
  for (qint64 t : {at(1, 2, 3), at(14, 32, 7), at(23, 59, 59)})
    EXPECT_LE(std::llabs(xToTime(timeToX(t, w, 140, 1000), w, 140, 1000) - t), 1);
  // 1m 배율에서 1px = 60ms
  const Window m1{at(14, 0), at(14, 1)};
  EXPECT_EQ(xToTime(141, m1, 140, 1000) - m1.from_us, 60'000);
  // 0 폭 · 0 길이에서도 나누지 않는다
  EXPECT_DOUBLE_EQ(timeToX(at(1, 0), Window{w.from_us, w.from_us}, 140, 1000), 140);
  EXPECT_EQ(xToTime(500, w, 140, 0), w.from_us);
}

TEST_F(TimelineTest, FlagsClusterWithinGapAndKeepHighestSeverity) {
  const Window w{dayStart(), dayStart() + 24 * kHour};  // 1000px → 1px = 86.4초
  const QList<Flag> flags = {
      {at(10, 0, 0), "motion", "info", "cam1"},
      {at(10, 5, 0), "intrusion", "critical", "cam1"},  // 3.5px 뒤 → 묶음
      {at(10, 12, 0), "line", "warning", "cam1"},       // 첫 깃발에서 8.3px → 묶음
      {at(10, 20, 0), "motion", "info", "cam1"},        // 13.9px → 새 묶음
      {at(12, 0, 0), "io", "warning", "cam1"},
      {dayStart() - kSec, "old", "critical", "cam1"},  // 범위 밖
  };
  const auto c = clusterFlags(flags, w, 0, 1000, 10);
  ASSERT_EQ(c.size(), 3);
  EXPECT_EQ(c[0].flags.size(), 3);
  EXPECT_EQ(c[0].severity, "critical");
  EXPECT_EQ(c[0].flags.first().type, "motion");
  EXPECT_EQ(c[1].flags.size(), 1);
  EXPECT_EQ(c[2].severity, "warning");
  EXPECT_EQ(severitySymbol("critical"), "◆");
  EXPECT_EQ(severitySymbol("warning"), "▲");
  EXPECT_EQ(severitySymbol("info"), "●");
  // 1m 로 좁히면 모두 따로 보인다
  const auto fine = clusterFlags(flags, Window{at(10, 0), at(10, 30)}, 0, 1000, 10);
  EXPECT_EQ(fine.size(), 4);
}

TEST_F(TimelineTest, WidgetDragSelectsRangeAndClickSeeks) {
  Fixture f;
  std::optional<std::pair<qint64, qint64>> range;
  std::optional<qint64> seek;
  QObject::connect(&f.w, &TimelineWidget::rangeSelected, [&](qint64 s, qint64 e) { range = {s, e}; });
  QObject::connect(&f.w, &TimelineWidget::seekRequested, [&](qint64 t) { seek = t; });

  // 레인 위 끌기(오른쪽 → 왼쪽이어도 s < e)
  QTest::mousePress(f.canvas(), Qt::LeftButton, {}, f.pt(at(12, 0), f.laneY(0)));
  QTest::mouseMove(f.canvas(), f.pt(at(9, 0), f.laneY(0)));
  QTest::mouseRelease(f.canvas(), Qt::LeftButton, {}, f.pt(at(9, 0), f.laneY(0)));
  ASSERT_TRUE(range.has_value());
  EXPECT_NEAR(double(range->first - at(9, 0)), 0, 87 * kSec);  // 1px 이내
  EXPECT_NEAR(double(range->second - at(12, 0)), 0, 87 * kSec);
  EXPECT_FALSE(seek.has_value());
  EXPECT_EQ(f.w.selection().from_us, range->first);

  // 제자리 클릭 = 그 시각으로 이동 · 선택 지움
  QTest::mouseClick(f.canvas(), Qt::LeftButton, {}, f.pt(at(6, 0), f.laneY(1)));
  ASSERT_TRUE(seek.has_value());
  EXPECT_NEAR(double(*seek - at(6, 0)), 0, 87 * kSec);
  EXPECT_EQ(f.w.selection().span(), 0);
  EXPECT_EQ(f.w.playhead(), *seek);

  // 선택은 보이는 구간 밖으로 나가지 않는다
  range.reset();
  QTest::mousePress(f.canvas(), Qt::LeftButton, {}, f.pt(at(20, 0), f.laneY(0)));
  QTest::mouseMove(f.canvas(), QPoint(f.w.laneArea().right() + 5, f.laneY(0)));
  QTest::mouseRelease(f.canvas(), Qt::LeftButton, {}, QPoint(f.w.laneArea().right() + 5, f.laneY(0)));
  ASSERT_TRUE(range.has_value());
  EXPECT_EQ(range->second, dayStart() + 24 * kHour);
}

TEST_F(TimelineTest, PlayheadDragSeeksOnceOnReleaseAndFreezesWindow) {
  Fixture f;
  f.w.setScale(Scale::H1);
  f.w.setPlayhead(at(14, 30));
  const Window before = f.w.window();
  int seeks = 0;
  qint64 last = 0;
  QObject::connect(&f.w, &TimelineWidget::seekRequested, [&](qint64 t) { ++seeks, last = t; });

  const int y = f.laneY(0);
  QTest::mousePress(f.canvas(), Qt::LeftButton, {}, f.pt(at(14, 30), y));  // 재생 헤드 잡기
  QTest::mouseMove(f.canvas(), f.pt(at(14, 45), y));
  f.w.setPlayhead(at(14, 31));  // 끄는 동안 재생기가 보낸 값은 미룬다
  EXPECT_EQ(f.w.window().from_us, before.from_us);  // 가운데 맞추기로 따라 움직이지 않음
  EXPECT_NEAR(double(f.w.playhead() - at(14, 45)), 0, 4 * kSec);
  EXPECT_EQ(seeks, 0);
  QTest::mouseRelease(f.canvas(), Qt::LeftButton, {}, f.pt(at(14, 45), y));
  EXPECT_EQ(seeks, 1);
  EXPECT_NEAR(double(last - at(14, 45)), 0, 4 * kSec);
  EXPECT_EQ(f.w.playhead(), at(14, 31));  // 미룬 값이 놓은 뒤 들어감
  EXPECT_EQ(f.w.selection().span(), 0);

  // 눈금 줄에서 끌어도 이동
  QTest::mousePress(f.canvas(), Qt::LeftButton, {}, f.pt(at(14, 20), 10));
  QTest::mouseRelease(f.canvas(), Qt::LeftButton, {}, f.pt(at(14, 20), 10));
  EXPECT_EQ(seeks, 2);
  EXPECT_NEAR(double(last - at(14, 20)), 0, 4 * kSec);
}

TEST_F(TimelineTest, FlagClickActivatesFirstFlagOfItsLane) {
  Fixture f;
  f.w.setFlags({{at(8, 0), "motion", "info", "cam1", "e1"},
                {at(8, 2), "intrusion", "critical", "cam1", "e2"},
                {at(16, 0), "line", "warning", "cam2", "e3"}});
  ASSERT_EQ(f.w.clustersForLane(0).size(), 1);
  EXPECT_EQ(f.w.clustersForLane(0).first().flags.size(), 2);
  ASSERT_EQ(f.w.clustersForLane(1).size(), 1);
  std::optional<Flag> got;
  std::optional<qint64> seek;
  QObject::connect(&f.w, &TimelineWidget::flagActivated, [&](const Flag& fl) { got = fl; });
  QObject::connect(&f.w, &TimelineWidget::seekRequested, [&](qint64 t) { seek = t; });
  const int flagY = TimelineWidget::kRulerHeight + TimelineWidget::kLaneHeight + 8;  // 두 번째 레인 깃발 머리
  QTest::mouseClick(f.canvas(), Qt::LeftButton, {}, f.pt(at(16, 0), flagY));
  ASSERT_TRUE(got.has_value());
  EXPECT_EQ(got->id, "e3");
  EXPECT_FALSE(seek.has_value());
  // 다른 레인의 같은 시각에는 깃발이 없다 → 이동
  QTest::mouseClick(f.canvas(), Qt::LeftButton, {}, f.pt(at(16, 0), flagY - TimelineWidget::kLaneHeight));
  EXPECT_TRUE(seek.has_value());
  // 묶음을 누르면 가장 이른 깃발
  got.reset();
  QTest::mouseClick(f.canvas(), Qt::LeftButton, {}, f.pt(at(8, 0), TimelineWidget::kRulerHeight + 8));
  ASSERT_TRUE(got.has_value());
  EXPECT_EQ(got->id, "e1");
}

TEST_F(TimelineTest, WheelAndButtonsChangeScale) {
  Fixture f;
  QList<Scale> changes;
  QObject::connect(&f.w, &TimelineWidget::scaleChanged, [&](Scale s) { changes << s; });
  const QPointF pos(600, 40);
  QWheelEvent up(pos, f.canvas()->mapToGlobal(pos), {}, QPoint(0, 120), Qt::NoButton, {}, Qt::NoScrollPhase, false);
  QApplication::sendEvent(f.canvas(), &up);
  EXPECT_EQ(f.w.scale(), Scale::H12);
  QWheelEvent down(pos, f.canvas()->mapToGlobal(pos), {}, QPoint(0, -120), Qt::NoButton, {}, Qt::NoScrollPhase, false);
  QApplication::sendEvent(f.canvas(), &down);
  QApplication::sendEvent(f.canvas(), &down);  // 24h 에서 더 넓어지지 않음 → 신호 없음
  EXPECT_EQ(f.w.scale(), Scale::H24);
  auto* b = f.w.findChild<QToolButton*>(QStringLiteral("timelineScale-10m"));
  ASSERT_NE(b, nullptr);
  b->click();
  EXPECT_EQ(f.w.scale(), Scale::M10);
  EXPECT_TRUE(b->isChecked());
  EXPECT_EQ(changes, (QList<Scale>{Scale::H12, Scale::H24, Scale::M10}));
  // 코드로 바꾸면 버튼만 따라가고 신호는 없다
  f.w.setScale(Scale::M1);
  EXPECT_TRUE(f.w.findChild<QToolButton*>(QStringLiteral("timelineScale-1m"))->isChecked());
  EXPECT_EQ(changes.size(), 3);
  // 그리기(테마 바꿈 포함)가 깨지지 않는다
  f.w.setBookmarks({{at(14, 0), at(14, 10), QStringLiteral("정문 출입")}});
  f.w.setPlayhead(at(14, 5));
  EXPECT_FALSE(f.w.grab().isNull());
  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  EXPECT_FALSE(f.w.grab().isNull());
}

TEST_F(TimelineTest, TimelineResponseBecomesLanesWithGapsAndFlags) {
  const json body = {{"cameras",
                      {{{"id", "cam2"},
                        {"spans", {{at(1, 0), at(2, 0), 1}, {at(3, 0), at(4, 0), 3}, {at(4, 0), at(5, 0), 2}}},
                        {"events", {{at(1, 30), "motion", "ev1", 1}, {at(3, 10), "intrusion", "ev2", 3}}}},
                       {{"id", "cam1"}, {"spans", json::array()}, {"events", {{at(9, 0), "offline", "ev3", 2}}}}}}};
  const auto lanes = lanesFromTimeline(body, {"cam1", "cam2", "camX"}, at(0, 0), at(6, 0));
  ASSERT_EQ(lanes.size(), 2);  // 응답에 없는 camX 는 뺀다 · 요청 순서
  EXPECT_EQ(lanes[0].camera, "cam1");
  ASSERT_EQ(lanes[0].spans.size(), 1);  // 녹화 없음 → 전체 공백
  EXPECT_EQ(lanes[0].spans[0].kind, SpanKind::Gap);
  const auto& s = lanes[1].spans;
  ASSERT_EQ(s.size(), 6);
  EXPECT_EQ(s[0].kind, SpanKind::Gap);  // 0~1시
  EXPECT_EQ(s[0].e, at(1, 0));
  EXPECT_EQ(s[1].kind, SpanKind::Continuous);
  EXPECT_EQ(s[2].kind, SpanKind::Gap);  // 2~3시
  EXPECT_EQ(s[3].kind, SpanKind::Event);
  EXPECT_EQ(s[4].kind, SpanKind::Continuous);  // 스케줄 녹화도 연속 막대
  EXPECT_EQ(s[5].kind, SpanKind::Gap);  // 5~6시(until)
  EXPECT_EQ(s[5].e, at(6, 0));
  // 지금(until) 뒤는 공백으로 채우지 않는다
  const auto partial = lanesFromTimeline(body, {"cam2"}, at(0, 0), at(4, 30));
  EXPECT_EQ(partial[0].spans.last().kind, SpanKind::Continuous);

  const auto flags = flagsFromTimeline(body);
  ASSERT_EQ(flags.size(), 3);
  EXPECT_EQ(flags[1].severity, "critical");
  EXPECT_EQ(flags[1].camera, "cam2");
  EXPECT_EQ(flags[1].id, "ev2");
  EXPECT_EQ(flags[2].severity, "warning");
  EXPECT_EQ(flags[0].severity, "info");
  EXPECT_TRUE(lanesFromTimeline(json(), {"cam1"}, 0, 1).isEmpty());
  EXPECT_TRUE(flagsFromTimeline(json::array()).isEmpty());
}

TEST_F(TimelineTest, RecordingIndexClientClassifiesServerAnswers) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  const qint64 from = at(0, 0), to = at(1, 0);
  server.route("GET", "/api/v1/recordings/timeline", [&](const FakeHttpServer::Request& r) {
    if (r.query.queryItemValue("cameras") == "deny") return Response::error(403, "forbidden", "권한 없음");
    return Response::json(200, {{"cameras", {{{"id", "a"},
                                              {"spans", {{from + kMin, from + 2 * kMin, 1}}},
                                              {"events", {{from + kMin, "motion", "e1", 1}}}}}}});
  });
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  RecordingIndexClient client(&rest);

  const auto run = [&](const QStringList& cams) {
    std::optional<RecordingIndexClient::Result> got;
    client.fetch(cams, from, to, 500, [&](const RecordingIndexClient::Result& r) { got = r; });
    EXPECT_TRUE(waitFor([&] { return got.has_value(); }, 10000));
    return got.value_or(RecordingIndexClient::Result{});
  };

  auto r = run({"a", "b"});
  EXPECT_EQ(r.probe, ui::kit::Probe::Available);
  ASSERT_EQ(r.lanes.size(), 1);
  EXPECT_EQ(r.lanes[0].spans.size(), 3);  // 공백 · 연속 · 공백
  EXPECT_EQ(r.flags.size(), 1);
  const auto req = server.requests("GET", "/api/v1/recordings/timeline").last();
  EXPECT_EQ(req.query.queryItemValue("cameras", QUrl::FullyDecoded), "a,b");
  EXPECT_EQ(req.query.queryItemValue("from").toLongLong(), from);
  EXPECT_EQ(req.query.queryItemValue("to").toLongLong(), to);
  EXPECT_EQ(req.query.queryItemValue("res_ms"), "500");

  EXPECT_EQ(run({"deny"}).probe, ui::kit::Probe::NoPermission);

  // 엔드포인트가 없는 서버 → ServerPending(가짜 레인 없음)
  FakeHttpServer bare;
  ASSERT_TRUE(bare.listen());
  rest.setBaseUrl(bare.url());
  r = run({"a"});
  EXPECT_EQ(r.probe, ui::kit::Probe::ServerPending);
  EXPECT_TRUE(r.lanes.isEmpty());

  // 연결 실패 → Error
  bare.close();
  r = run({"a"});
  EXPECT_EQ(r.probe, ui::kit::Probe::Error);
  EXPECT_EQ(r.api.error.http_status, 0);
  EXPECT_FALSE(RecordingIndexClient::endpoint().isEmpty());
}

TEST_F(TimelineTest, RecordingIndexClientGoneSkipsCallback) {
  FakeHttpServer server;
  ASSERT_TRUE(server.listen());
  server.route("GET", "/api/v1/recordings/timeline", [](const auto&) {
    Response r = Response::json(200, {{"cameras", json::array()}});
    r.delay_ms = 200;
    return r;
  });
  net::RestClient rest;
  rest.setBaseUrl(server.url());
  bool called = false;
  auto* client = new RecordingIndexClient(&rest);
  client->fetch({"a"}, 1, 2, 0, [&](const RecordingIndexClient::Result&) { called = true; });
  delete client;
  QTest::qWait(500);
  EXPECT_FALSE(called);
}
