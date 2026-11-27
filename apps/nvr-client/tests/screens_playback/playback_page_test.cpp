// 재생 화면(S4) 시험 — 가짜 REST(카메라 · 타임라인 · 달력 · 북마크) + 가짜 Media 서버로 화면 요소 · 놓기 · 배속 · 달력 ·
// 녹화 없는 날 · 시각 직접 입력 · 이벤트 이동 · 북마크(서버 준비 중 / 있음) · 내보내기 의도 · 설치(의도 · 동작 · 메뉴)를 본다.
#include <QAbstractButton>
#include <QAction>
#include <QButtonGroup>
#include <QDateTime>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QShortcut>
#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/playback/calendar_popup.h"
#include "screens/playback/playback_page.h"
#include "screens/playback/playback_tile.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/fake_media_server.h"
#include "support/qt_test_util.h"
#include "screens/playback/playback_timeline.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::playback;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::FakeMediaServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
namespace proto = nvr::media;

namespace {

const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));
const QDate kToday(2026, 10, 23);  // 금요일

qint64 at(QDate d, int h, int m, int s = 0) { return QDateTime(d, QTime(h, m, s), kSeoul).toMSecsSinceEpoch() * 1000; }

const qint64 kNow = at(kToday, 15, 0);
constexpr qint64 kSec = 1'000'000;

class PlaybackPageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    ASSERT_TRUE(media_.listen());
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "a"}, {"name", "정문"}}, {{"id", "b"}, {"name", "로비"}}}));
    });
    http_.route("GET", "/api/v1/recordings/timeline", [this](const FakeHttpServer::Request& r) {
      const qint64 from = r.query.queryItemValue("from").toLongLong();
      json cams = json::array();
      for (const QString& c : r.query.queryItemValue("cameras").split(',')) {
        json spans = json::array(), events = json::array();
        if (!empty_day_) {
          spans.push_back({from, from + 3600 * kSec, 1});
          if (c == "a") events.push_back({from + 600 * kSec, "motion", "ev1", 2});
          if (c == "b") events.push_back({from + 1800 * kSec, "intrusion", "ev2", 3});
        }
        cams.push_back({{"id", c.toStdString()}, {"spans", spans}, {"events", events}});
      }
      return Response::json(200, {{"cameras", cams}});
    });
    http_.route("GET", "/api/v1/recordings/calendar", [](const FakeHttpServer::Request& r) {
      const bool a = r.query.queryItemValue("camera") == "a";
      return Response::json(200, {{"days",
                                   {{"2026-10-01", {{"rec", a}, {"events", 2}}},
                                    {"2026-10-02", {{"rec", !a}, {"events", 1}}},
                                    {"2026-10-23", {{"rec", true}, {"events", 5}}}}}});
    });
    rest_.setBaseUrl(http_.url());
    page_ = std::make_unique<PlaybackPage>(deps());
    page_->resize(1440, 860);
  }

  PlaybackPage::Deps deps() {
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
    return d;
  }

  template <class T = QWidget>
  T* find(const QString& name) const {
    return page_->objectName() == name ? qobject_cast<T*>(page_.get()) : page_->findChild<T*>(name);
  }

  // 카메라 a · b 를 놓고 타임라인이 올 때까지
  void openAB(qint64 when = at(kToday, 10, 0)) {
    page_->openAt({QStringLiteral("a"), QStringLiteral("b")}, when);
    // 불러오는 동안에도 레인 자리(이름 + 빈 바탕)가 보이므로 타임라인 표시가 '준비됨' 이 될 때까지
    ASSERT_TRUE(waitFor([&] { return find("S4-11-note")->property("screenState").toString() == QLatin1String("ready"); }));
    ASSERT_EQ(page_->timeline()->lanes().size(), 2);
  }

  FakeHttpServer http_;
  FakeMediaServer media_;
  net::RestClient rest_;
  bool empty_day_ = false;
  std::unique_ptr<PlaybackPage> page_;
};

}  // namespace

// 화면 요소는 와이어프레임 요소 ID 로 찾을 수 있다.
TEST_F(PlaybackPageTest, ElementIds) {
  for (const char* id : {"S4", "S4-01-1", "S4-01-2", "S4-01-3", "S4-01-4", "S4-02", "S4-03", "S4-04", "S4-05-sync",
                         "S4-05-zoom", "S4-05-snapshot", "S4-05-bookmark", "S4-05-export", "S4-06", "S4-06-mode-region",
                         "S4-06-mode-group", "S4-06-mode-all", "S4-06-list", "S4-07", "S4-07-1", "S4-07-4",
                         "S4-08-eventPrev", "S4-08-reverse", "S4-08-framePrev", "S4-08-toggle", "S4-08-frameNext",
                         "S4-08-forward", "S4-08-eventNext", "S4-09-r8", "S4-09-r4", "S4-09-r1", "S4-09-0.1",
                         "S4-09-0.5", "S4-09-1", "S4-09-6", "S4-09-32", "S4-10-24h", "S4-10-4h", "S4-10-5m", "S4-10-1m", "S4-11",
                         "S4-11-legend", "S4-11-swatch-fail", "S4-13", "S4-13-settings", "S4-14", "S4-14-filter-all",
                         "S4-14-filter-motion", "S4-14-filter-intrusion", "S4-14-filter-line", "S4-14-range",
                         "S4-14-close"})
    EXPECT_NE(find(QString::fromLatin1(id)), nullptr) << id;
  EXPECT_EQ(find("S4-09-0.25"), nullptr);  // 캔버스 · 요소 표 S4-09 는 12단계(0.25 없음)
  EXPECT_EQ(speedSteps().size(), find("S4-09")->findChildren<QAbstractButton*>().size());
  // S4-10 축척 9단계(캔버스 scales) — 단추는 줄바꿈 항목이라 요소 ID 는 단추 묶음이 갖는다
  auto* scales = page_->findChild<QButtonGroup*>(QStringLiteral("S4-10"));
  ASSERT_NE(scales, nullptr);
  EXPECT_EQ(scales->buttons().size(), 9);
  // S4-11 범례 7종(캔버스 kinds): 연속 · 이벤트 · 장애 공백(⚠) · 스케줄 외 · 권한 밖 · 다른 노드 · 없음
  for (const char* k : {"continuous", "event", "fail", "schedule", "denied", "elsewhere", "none"}) {
    EXPECT_NE(find(QStringLiteral("S4-11-legend-") + QLatin1String(k)), nullptr) << k;
    EXPECT_NE(find(QStringLiteral("S4-11-swatch-") + QLatin1String(k)), nullptr) << k;
  }
  EXPECT_NE(find("S4-11-legend-warn"), nullptr);
  EXPECT_EQ(find<QAbstractButton>("S4-01-2")->isChecked(), true);
  EXPECT_EQ(find<QPushButton>("S4-02")->text(), QStringLiteral("2026-10-23 (금)"));
  EXPECT_EQ(find<QLabel>("S4-04")->text(), QStringLiteral("전체 프레임"));
  EXPECT_TRUE(find<QAbstractButton>("S4-05-sync")->isChecked());
  EXPECT_TRUE(find<QAbstractButton>("S4-10-24h")->isChecked());
  EXPECT_EQ(find("S4-07-1")->property("playState").toString(), QStringLiteral("empty"));
  EXPECT_EQ(find("S4-11-note")->property("screenState").toString(), QStringLiteral("empty"));
  EXPECT_EQ(find<QLabel>("S4-13")->text(), QStringLiteral("세그먼트 — · GOP — · —"));
  EXPECT_EQ(page_->timeText(), QStringLiteral("--:--:--.---"));
  // 아이콘만 있는 단추는 접근 이름 + 툴팁(단축키)
  EXPECT_EQ(find("S4-05-snapshot")->accessibleName(), QStringLiteral("스냅샷"));
  EXPECT_TRUE(find("S4-05-zoom")->toolTip().contains(QStringLiteral("(Z)")));
  EXPECT_EQ(page_->timeline()->rangeFrom(), at(kToday, 0, 0));
}

// playback.open 과 같은 길 — 카메라를 놓고 그 시각부터 연다(동기 재생 OPEN_PLAYBACK 하나).
TEST_F(PlaybackPageTest, OpenAtLoadsTilesAndTimeline) {
  page_->refreshCameras();
  ASSERT_TRUE(waitFor([&] { return find<QListWidget>("S4-06-list")->count() == 2; }));
  const qint64 when = at(kToday, 10, 0);
  openAB(when);
  EXPECT_EQ(find("S4-07-1")->property("camera").toString(), QStringLiteral("a"));
  EXPECT_EQ(find("S4-07-2")->property("camera").toString(), QStringLiteral("b"));
  EXPECT_EQ(find("S4-07-1")->property("playState").toString(), QStringLiteral("loading"));
  EXPECT_EQ(find("S4-07-3")->property("playState").toString(), QStringLiteral("empty"));
  EXPECT_EQ(page_->timeline()->lanes()[0].label, QStringLiteral("정문"));
  EXPECT_EQ(page_->flags().size(), 2);
  EXPECT_EQ(find<QListWidget>("S4-14-list")->count(), 2);
  EXPECT_EQ(page_->timeText(), QStringLiteral("10:00:00.000"));
  EXPECT_EQ(find("S4-03")->property("timeText").toString(), QStringLiteral("10:00:00.000"));
  EXPECT_FALSE(find("S4-11-note")->isVisible() && page_->isVisible());
  ASSERT_TRUE(waitFor([&] { return !media_.receivedOf(proto::MsgType::OpenPlayback).empty(); }));
  EXPECT_EQ(media_.receivedOf(proto::MsgType::OpenPlayback)[0].json,
            (json{{"stream_id", 1}, {"cameras", {"a", "b"}}, {"start_us", when}, {"speed", 1.0}}));
  // 영상이 오면 타일 이름 줄 · 상태가 바뀐다
  media_.sendJson(proto::MsgType::Gap, 0x80000010u, {{"stream_id", 0x80000010u}, {"from_us", when}, {"next_us", when + 90 * kSec}});
  ASSERT_TRUE(waitFor([&] { return find("S4-07-1")->property("playState").toString() == QStringLiteral("gap"); }));
  EXPECT_EQ(page_->tile(0)->centerText(), QStringLiteral("이 시각 녹화 없음 · 다음 녹화 10:01:30 · 자동으로 이어 재생"));
}

TEST_F(PlaybackPageTest, SpeedButtonsAndBadge) {
  openAB();
  find<QAbstractButton>("S4-09-8")->click();
  EXPECT_EQ(page_->engine()->speed(), 8);
  EXPECT_TRUE(find<QAbstractButton>("S4-09-8")->isChecked());
  EXPECT_EQ(find<QLabel>("S4-04")->text(), QStringLiteral("I-frame 전용 · 최대 15장/초"));
  EXPECT_TRUE(find("S4-04")->property("keyframeOnly").toBool());
  page_->speedUp();
  EXPECT_EQ(page_->engine()->speed(), 16);
  find<QAbstractButton>("S4-09-0.5")->click();
  EXPECT_EQ(find<QLabel>("S4-04")->text(), QStringLiteral("슬로 모션"));
  EXPECT_FALSE(find("S4-04")->property("keyframeOnly").toBool());
  page_->playReverse();
  EXPECT_EQ(page_->engine()->speed(), -1);
  page_->playReverse();
  EXPECT_EQ(page_->engine()->speed(), -4);
  EXPECT_EQ(find<QLabel>("S4-04")->text(), QStringLiteral("역재생 · I-frame"));
  page_->playForward();
  EXPECT_EQ(page_->engine()->speed(), 1);
  page_->stop();
  EXPECT_FALSE(page_->engine()->playing());
  EXPECT_FALSE(find("S4-08-toggle")->property("playing").toBool());
  EXPECT_EQ(find("S4-08-toggle")->accessibleName(), QStringLiteral("재생"));
  find<QAbstractButton>("S4-08-toggle")->click();
  EXPECT_TRUE(page_->engine()->playing());
  ASSERT_TRUE(waitFor([&] {
    for (const auto& r : media_.receivedOf(proto::MsgType::Control))
      if (r.json == json{{"stream_id", 1}, {"op", "speed"}, {"value", 8.0}}) return true;
    return false;
  }));
}

// 서버에 북마크가 없으면(404) 서버 준비 중으로 알린다 — 생기면 더하고 타임라인에 다시 읽는다.
TEST_F(PlaybackPageTest, Bookmarks) {
  QSignalSpy notice(page_.get(), &PlaybackPage::notice);
  openAB();
  ASSERT_TRUE(waitFor([&] { return page_->bookmarkProbe() == ui::kit::Probe::ServerPending; }));
  EXPECT_EQ(find("S4-05-bookmark")->property("screenState").toString(), QStringLiteral("server_pending"));
  page_->bookmarkHere();
  ASSERT_TRUE(waitFor([&] { return notice.count() == 1; }));
  EXPECT_TRUE(notice.at(0).at(0).toString().contains(QStringLiteral("서버 준비 중")));
  const auto posts = http_.requests("POST", "/api/v1/bookmarks");
  ASSERT_EQ(posts.size(), 1);
  EXPECT_EQ(posts[0].json(), (json{{"camera", "a"}, {"at_us", at(kToday, 10, 0)}}));

  json saved = json::array();
  http_.route("POST", "/api/v1/bookmarks", [&](const FakeHttpServer::Request& r) {
    saved.push_back(r.json());
    return Response::json(201, {{"id", "bm1"}});
  });
  http_.route("GET", "/api/v1/bookmarks", [&](const auto&) { return Response::json(200, {{"bookmarks", saved}}); });
  page_->addBookmark(QStringLiteral("b"), at(kToday, 11, 0), at(kToday, 11, 5));
  ASSERT_TRUE(waitFor([&] { return page_->timeline()->bookmarks().size() == 1; }));
  EXPECT_EQ(page_->timeline()->bookmarks()[0].e, at(kToday, 11, 5));
  EXPECT_EQ(page_->bookmarkProbe(), ui::kit::Probe::Available);
  EXPECT_TRUE(notice.last().at(0).toString().startsWith(QStringLiteral("북마크를 더했습니다")));
  EXPECT_TRUE(find("S4-05-bookmark")->property("screenState").toString().isEmpty());

  // S21 클라이언트 맞춤(f304): 목록이 된 서버의 POST 404 = 카메라가 없거나 그 카메라에 BOOKMARK 가 없다 —
  // 북마크 기능을 서버 준비 중으로 굳히지 않고 알림만
  http_.route("POST", "/api/v1/bookmarks", [](const auto&) { return Response::error(404, "not_found", "카메라가 없다"); });
  const int before = notice.count();
  page_->addBookmark(QStringLiteral("b"), at(kToday, 12, 0));
  ASSERT_TRUE(waitFor([&] { return notice.count() == before + 1; }));
  EXPECT_TRUE(notice.last().at(0).toString().contains(QStringLiteral("카메라가 없거나 북마크 권한이 없습니다")))
      << notice.last().at(0).toString().toStdString();
  EXPECT_EQ(page_->bookmarkProbe(), ui::kit::Probe::Available);
  EXPECT_TRUE(find("S4-05-bookmark")->property("screenState").toString().isEmpty());
}

// X — 고른 구간(없으면 보이는 타임라인 구간)을 export.open 으로 넘긴다.
TEST_F(PlaybackPageTest, ExportIntent) {
  QSignalSpy intent(page_.get(), &PlaybackPage::intentRequested);
  QSignalSpy notice(page_.get(), &PlaybackPage::notice);
  page_->exportSelection();
  EXPECT_EQ(intent.count(), 0);
  EXPECT_EQ(notice.count(), 1);
  openAB();
  page_->exportSelection();
  ASSERT_EQ(intent.count(), 1);
  EXPECT_EQ(intent.at(0).at(0).toString(), QStringLiteral("export.open"));
  const QVariantMap args = intent.at(0).at(1).toMap();
  EXPECT_EQ(args.value("cameras").toStringList(), (QStringList{"a", "b"}));
  EXPECT_EQ(args.value("start_us").toLongLong(), at(kToday, 0, 0));
  EXPECT_EQ(args.value("end_us").toLongLong(), at(kToday.addDays(1), 0, 0));
}

TEST_F(PlaybackPageTest, NoRecordingDay) {
  empty_day_ = true;
  openAB(at(kToday.addDays(-12), 9, 0));
  EXPECT_EQ(page_->day(), QDate(2026, 10, 11));
  ASSERT_TRUE(waitFor([&] { return !find("S4-11-norec")->isHidden(); }));
  EXPECT_EQ(find("S4-11-norec")->findChild<QLabel*>()->text(), QStringLiteral("10월 11일 녹화 없음"));
  EXPECT_EQ(find<QPushButton>("S4-11-prevDay")->text(), QStringLiteral("‹ 10월 10일"));
  EXPECT_EQ(find<QPushButton>("S4-11-nextDay")->text(), QStringLiteral("10월 12일 ›"));
  // 녹화 없는 날 = 장애 공백이 아니다 — 레인은 바탕만 · 재생 위치 없음 · 타일 "이 날 녹화 없음"(캔버스 상태 보기)
  for (const Lane& l : page_->timeline()->lanes()) {
    EXPECT_TRUE(l.spans.isEmpty());
    EXPECT_TRUE(l.mode.isEmpty());  // 녹화 모드 부제는 평상일 때만(캔버스 lanes.mode)
  }
  EXPECT_FALSE(page_->timeline()->playheadVisible());
  EXPECT_EQ(page_->tile(0)->centerText(), QStringLiteral("이 날 녹화 없음"));
  EXPECT_EQ(find<QLabel>("S4-14-empty")->text(), QStringLiteral("이 날 이벤트 없음"));
  find<QPushButton>("S4-11-prevDay")->click();
  EXPECT_EQ(page_->day(), QDate(2026, 10, 10));
  EXPECT_EQ(find<QPushButton>("S4-02")->text(), QStringLiteral("2026-10-10 (토)"));
  // nextDay — 다음 날로(캔버스 day + 1)
  ASSERT_TRUE(waitFor([&] { return find<QPushButton>("S4-11-nextDay")->text() == QStringLiteral("10월 11일 ›"); }));
  EXPECT_TRUE(find<QPushButton>("S4-11-nextDay")->isEnabled());
  find<QPushButton>("S4-11-nextDay")->click();
  EXPECT_EQ(page_->day(), QDate(2026, 10, 11));
  EXPECT_EQ(find<QPushButton>("S4-02")->text(), QStringLiteral("2026-10-11 (일)"));
  ASSERT_TRUE(waitFor([&] {
    return !find("S4-11-norec")->isHidden() &&
           find("S4-11-norec")->findChild<QLabel*>()->text() == QStringLiteral("10월 11일 녹화 없음");
  }));
}

// nextDay — 오늘이 녹화 없는 날이면 [다음 날] 은 비활성 + 툴팁(오지 않은 날은 고를 수 없다), 눌러도 날이 바뀌지 않는다.
TEST_F(PlaybackPageTest, NoRecordingTodayDisablesNextDay) {
  empty_day_ = true;
  openAB(at(kToday, 9, 0));
  ASSERT_TRUE(waitFor([&] { return !find("S4-11-norec")->isHidden(); }));
  auto* next = find<QPushButton>("S4-11-nextDay");
  EXPECT_EQ(next->text(), QStringLiteral("10월 24일 ›"));
  EXPECT_FALSE(next->isEnabled());
  EXPECT_EQ(next->toolTip(), QStringLiteral("오지 않은 날은 고를 수 없습니다"));
  next->click();  // 비활성 단추는 눌리지 않는다
  EXPECT_EQ(page_->day(), kToday);
  EXPECT_TRUE(find<QPushButton>("S4-11-prevDay")->isEnabled());
}

// 달력: 카메라마다 calendar 를 불러 합치고, 오지 않은 날은 고를 수 없다. 날을 고르면 그날 같은 시각으로.
TEST_F(PlaybackPageTest, Calendar) {
  openAB(at(kToday, 10, 0));
  page_->showCalendar();
  CalendarPopup* cal = page_->calendar();
  ASSERT_TRUE(waitFor([&] { return cal->days().size() == 3; }));
  const auto reqs = http_.requests("GET", "/api/v1/recordings/calendar");
  ASSERT_GE(reqs.size(), 2);
  EXPECT_EQ(reqs[0].query.queryItemValue("month"), QStringLiteral("2026-10"));
  EXPECT_EQ(reqs[0].query.queryItemValue("tz_offset_min"), QStringLiteral("540"));
  EXPECT_TRUE(cal->dayButton(1)->property("rec").toBool());
  EXPECT_TRUE(cal->dayButton(2)->property("rec").toBool());
  EXPECT_EQ(cal->dayButton(1)->property("events").toInt(), 4);  // 두 카메라의 이벤트 수를 더한다
  EXPECT_EQ(cal->dayButton(23)->property("events").toInt(), 10);
  EXPECT_FALSE(cal->dayButton(3)->property("rec").toBool());
  EXPECT_TRUE(cal->dayButton(23)->isEnabled());
  EXPECT_FALSE(cal->dayButton(24)->isEnabled());
  EXPECT_EQ(cal->dayButton(20)->objectName(), QStringLiteral("S4-02-day-20"));
  cal->dayButton(20)->click();
  EXPECT_EQ(page_->day(), QDate(2026, 10, 20));
  EXPECT_FALSE(cal->isVisible());
  EXPECT_EQ(page_->engine()->position(), at(QDate(2026, 10, 20), 10, 0));
}

TEST_F(PlaybackPageTest, GotoTimeAndEvents) {
  QSignalSpy notice(page_.get(), &PlaybackPage::notice);
  openAB(at(kToday, 0, 0));
  EXPECT_TRUE(page_->gotoText(QStringLiteral("0:05")));
  EXPECT_EQ(page_->engine()->position(), at(kToday, 0, 5));
  EXPECT_TRUE(find("S4-03-input")->isHidden());
  EXPECT_FALSE(page_->gotoText(QStringLiteral("모레 10:00")));
  EXPECT_FALSE(page_->gotoText(QStringLiteral("+1h")));  // 지금 뒤는 녹화가 없다
  EXPECT_EQ(notice.count(), 2);
  EXPECT_TRUE(page_->gotoText(QStringLiteral("어제 14:30")));
  EXPECT_EQ(page_->day(), kToday.addDays(-1));
  EXPECT_EQ(page_->engine()->position(), at(kToday.addDays(-1), 14, 30));
  // 이벤트 이동은 이벤트 5초 전으로(깃발 = 0:10 · 0:30)
  EXPECT_TRUE(page_->gotoText(QStringLiteral("오늘 0:00")));
  ASSERT_TRUE(waitFor([&] { return page_->flags().size() == 2 && page_->flags()[0].at_us >= at(kToday, 0, 0); }));
  page_->gotoEvent(true);
  EXPECT_EQ(page_->engine()->position(), at(kToday, 0, 10) - 5 * kSec);
  page_->gotoEvent(true);
  EXPECT_EQ(page_->engine()->position(), at(kToday, 0, 30) - 5 * kSec);
  page_->gotoEvent(true);
  EXPECT_TRUE(notice.last().at(0).toString().contains(QStringLiteral("다음 이벤트가 없습니다")));
  page_->gotoEvent(false);
  EXPECT_EQ(page_->engine()->position(), at(kToday, 0, 10) - 5 * kSec);
}

// 타일에 카메라를 끌어 놓으면 그 칸에 놓고, 처음이면 재생을 연다. 칸보다 많아지면 분할을 늘린다.
TEST_F(PlaybackPageTest, DropAndSplit) {
  page_->show();
  emit page_->tile(3)->cameraDropped(3, {QStringLiteral("b")});
  EXPECT_EQ(page_->engine()->cameras(), QStringList{QStringLiteral("b")});
  EXPECT_TRUE(page_->engine()->isOpen());
  EXPECT_EQ(page_->engine()->position(), kNow - 60 * kSec);  // 오늘은 1분 전부터
  emit page_->tile(0)->cameraDropped(0, {QStringLiteral("a")});
  EXPECT_EQ(page_->engine()->cameras(), QStringList{QStringLiteral("a")});
  QStringList many;
  for (int i = 0; i < 6; ++i) many << QStringLiteral("c%1").arg(i);
  emit page_->tile(1)->cameraDropped(1, many);
  EXPECT_EQ(page_->engine()->cameras().size(), 7);
  EXPECT_EQ(page_->split(), 3);
  EXPECT_TRUE(find<QAbstractButton>("S4-01-3")->isChecked());
  find<QAbstractButton>("S4-01-1")->click();
  EXPECT_EQ(page_->split(), 1);
  EXPECT_FALSE(page_->tile(0)->isHidden());
  EXPECT_TRUE(page_->tile(1)->isHidden());
  // 타일을 누르면 고른 타일(동기 끔일 때 제어 대상)
  page_->setSplit(3);
  QTest::mouseClick(page_->tile(2), Qt::LeftButton);
  EXPECT_EQ(page_->engine()->target(), 2);
  EXPECT_TRUE(page_->tile(2)->isSelected());
  find<QAbstractButton>("S4-05-sync")->click();
  EXPECT_FALSE(page_->engine()->sync());
}

// 검색 칸에서 Enter = 맨 위에 보이는 카메라를 다음 칸에 놓는다(키보드만으로 놓기 — E2E 도 이것을 쓴다).
TEST_F(PlaybackPageTest, SearchEnterPlacesCamera) {
  page_->refreshCameras();
  ASSERT_TRUE(waitFor([&] { return find<QListWidget>("S4-06-list")->count() == 2; }));
  auto* search = find<QLineEdit>("S4-06-search");
  search->setText(QStringLiteral("로비"));
  QTest::keyClick(search, Qt::Key_Return);
  EXPECT_EQ(page_->engine()->cameras(), QStringList{QStringLiteral("b")});
  search->setText(QStringLiteral("정문"));
  QTest::keyClick(search, Qt::Key_Return);
  EXPECT_EQ(page_->engine()->cameras(), (QStringList{QStringLiteral("b"), QStringLiteral("a")}));
  EXPECT_TRUE(find<QListWidget>("S4-06-list")->item(0)->data(Qt::UserRole + 1).toBool());  // 재생 중 표시
}

// 로그아웃 — 앞 사용자가 연 카메라 · 고른 타일 · 이벤트 카드 · 카메라 목록 · 검색어를 모두 비운다(다음 사용자에게 보이지 않게).
TEST_F(PlaybackPageTest, SignedOutClearsPreviousUser) {
  page_->show();
  page_->refreshCameras();
  ASSERT_TRUE(waitFor([&] { return find<QListWidget>("S4-06-list")->count() == 2; }));
  openAB();
  ASSERT_FALSE(page_->engine()->cameras().isEmpty());
  QTest::mouseClick(page_->tile(1), Qt::LeftButton);
  ASSERT_TRUE(page_->tile(1)->isSelected());
  auto* events = find<QListWidget>("S4-14-list");
  ASSERT_GT(events->count(), 0);
  events->setCurrentRow(0);
  find<QLineEdit>("S4-06-search")->setText(QStringLiteral("정"));

  page_->signedOut();
  QCoreApplication::processEvents();  // 다음 차례의 트리 다시 그리기
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);  // 지운 카드 위젯

  EXPECT_TRUE(page_->engine()->cameras().isEmpty());
  EXPECT_FALSE(page_->engine()->isOpen());
  for (int i = 0; i < 4; ++i) {
    EXPECT_TRUE(page_->tile(i)->property("camera").toString().isEmpty()) << i;
    EXPECT_FALSE(page_->tile(i)->isSelected()) << i;
  }
  EXPECT_EQ(find<QListWidget>("S4-06-list")->count(), 0);
  EXPECT_TRUE(find<QLineEdit>("S4-06-search")->text().isEmpty());
  EXPECT_EQ(events->count(), 0);
  EXPECT_TRUE(page_->flags().isEmpty());
  EXPECT_TRUE(page_->timeline()->lanes().isEmpty());
  EXPECT_EQ(page_->timeline()->selection().span(), 0);
  EXPECT_FALSE(page_->saveFailed());
  // 앞 카메라 이름이 어느 라벨 · 툴팁 · 목록에도 남지 않는다
  for (const QString& name : {QStringLiteral("정문"), QStringLiteral("로비")}) {
    for (QLabel* l : page_->findChildren<QLabel*>()) {
      EXPECT_FALSE(l->text().contains(name)) << l->objectName().toStdString();
      EXPECT_FALSE(l->toolTip().contains(name)) << l->objectName().toStdString();
    }
    for (QListWidget* w : page_->findChildren<QListWidget*>())
      for (int i = 0; i < w->count(); ++i) EXPECT_FALSE(w->item(i)->text().contains(name));
  }
}

// 설치 — 재생 작업 공간 · 의도(playback.open · bookmark.add) · 단축키 동작.
TEST(PlaybackInstall, RegistersIntentsActionsMenu) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  layout::LayoutModel* model = nullptr;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), model, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installPlayback(ctx);
  EXPECT_TRUE(host.hasIntent(QStringLiteral("playback.open")));
  EXPECT_TRUE(host.hasIntent(QStringLiteral("bookmark.add")));

  auto* page = window.findChild<PlaybackPage*>(QStringLiteral("S4"));
  ASSERT_NE(page, nullptr);

  host.invoke(QStringLiteral("playback.open"), {{QStringLiteral("cameras"), QVariantList{QStringLiteral("cam1")}},
                                                {QStringLiteral("at_us"), at(kToday.addDays(-1), 8, 0)}});
  EXPECT_EQ(window.workspace(), Workspace::Playback);
  EXPECT_EQ(page->engine()->cameras(), QStringList{QStringLiteral("cam1")});
  EXPECT_EQ(page->engine()->position(), at(kToday.addDays(-1), 8, 0));

  registry.setActiveScopes({actions::Scope::Playback});  // 조립이 재생 작업 공간에서 켜는 범위
  registry.action(QStringLiteral("playback.speed.up"))->trigger();
  EXPECT_EQ(page->engine()->speed(), 2);
  registry.action(QStringLiteral("playback.toggle"))->trigger();
  EXPECT_FALSE(page->engine()->playing());
}

// S4: 스냅샷(S) · 디지털 줌(Z) · 되돌리기(Ctrl+Z)는 키맵 동작이 맡고, 화면 안 단축키는 꺼진다(같은 키가 두 번 걸려 모호해지지 않게)
TEST(PlaybackInstall, SnapshotZoomUndoComeFromKeymap) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installPlayback(ctx);
  auto* page = window.findChild<PlaybackPage*>(QStringLiteral("S4"));
  ASSERT_NE(page, nullptr);
  for (const char* id : {"playback.snapshot", "playback.zoom", "playback.undo"})
    ASSERT_NE(registry.action(QString::fromLatin1(id)), nullptr) << id;
  for (const char* local : {"S4-key-snapshot", "S4-key-zoom", "S4-key-undo"}) {
    auto* sc = page->findChild<QShortcut*>(QString::fromLatin1(local));
    ASSERT_NE(sc, nullptr) << local;
    EXPECT_FALSE(sc->isEnabled()) << local;
  }
  // 되돌릴 것이 없으면 화면 안 단축키와 같이 알린다
  registry.setActiveScopes({actions::Scope::Playback});
  QSignalSpy notice(page, &PlaybackPage::notice);
  registry.action(QStringLiteral("playback.undo"))->trigger();
  ASSERT_EQ(notice.size(), 1);
  EXPECT_EQ(notice[0][0].toString(), QStringLiteral("되돌릴 레이아웃 변경이 없습니다"));
}
