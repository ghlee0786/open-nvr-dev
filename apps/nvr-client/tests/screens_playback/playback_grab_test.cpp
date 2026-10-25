// 재생 화면(S4) 대조용 화면 찍기 — 와이어프레임 Playback.dc.html 과 같은 가짜 데이터(카메라 4대 · 레인 · 깃발 · 이벤트)로
// 주 창(1440×900, AppBar · 상태 표시줄 포함)을 띄워 PNG 로 남긴다. NVR_GRAB_DIR 가 없으면 건너뛴다(평소 ctest 에서는 돌지 않음).
//   NVR_GRAB_DIR=<폴더> ctest -R PlaybackGrab → <폴더>/playback-<상태>-<테마>.png
//   상태: normal(평상) · loading(불러오는 중) · norec(녹화 없는 날) · calendar(달력 펼침 — 팝업만 따로 찍어 붙인다)
// 비교: scripts/e2e-compare.ps1 -Board S4 -Client <png> [-State loading|"녹화 없는 날"]
#include <QApplication>
#include <QBuffer>
#include <QDateTime>
#include <QDockWidget>
#include <QFile>
#include <QFontDatabase>
#include <QTextStream>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QTest>
#include <gtest/gtest.h>

#include "nvrcore/media_protocol.h"
#include "screens/playback/calendar_popup.h"
#include "screens/playback/playback_page.h"
#include "screens/playback/playback_tile.h"
#include "support/fake_http_server.h"
#include "support/fake_media_server.h"
#include "support/qt_test_util.h"
#include "support/sample_video.h"
#include "screens/playback/playback_timeline.h"
#include "common/resource_types.h"
#include "ui/app_bar.h"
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
const QDate kToday(2026, 10, 23);
constexpr qint64 kSec = 1'000'000;
constexpr qint64 kMin = 60 * kSec;

qint64 at(QDate d, int h, int m, int s = 0, int ms = 0) {
  return QDateTime(d, QTime(h, m, s, ms), kSeoul).toMSecsSinceEpoch() * 1000;
}
const qint64 kNow = at(kToday, 14, 32, 10);
const qint64 kOpen = at(kToday, 14, 32, 7, 240);
uint32_t sub(uint32_t parent, uint32_t index) { return 0x80000000u + parent * 16 + index; }

// 카드 썸네일 — 캔버스 snaps 의 그림(어두운 장면 · 바닥 · 주황 상자 · 사람)과 같은 모양의 가짜 스냅샷(PNG — 이미지 플러그인 없이 읽힌다)
QByteArray thumbPng() {
  QImage img(320, 180, QImage::Format_RGB32);
  img.fill(QColor(0x10, 0x16, 0x1D));
  QPainter p(&img);
  p.setRenderHint(QPainter::Antialiasing);
  p.fillRect(QRect(0, 76, 320, 104), QColor(0x14, 0x1A, 0x22));
  p.setPen(QPen(QColor(0xFF, 0xA5, 0x3D), 3));
  p.drawRect(QRect(120, 70, 80, 70));
  p.setPen(Qt::NoPen);
  p.setBrush(QColor(0x3A, 0x46, 0x56));
  p.drawEllipse(QPointF(160, 98), 7, 7);
  p.drawRoundedRect(QRectF(153, 105, 14, 28), 3, 3);
  p.end();
  QByteArray png;
  QBuffer buf(&png);
  buf.open(QIODevice::WriteOnly);
  img.save(&buf, "PNG");
  return png;
}

struct Cam {
  const char* id;
  const char* name;
  const char* region;
  int perms;
};
// 캔버스 트리: 본관동 › 정문(정문 PTZ-01 · BulletCam1) · 1층 로비(DomeCam1 · DomeCam2) / 주차장(BulletCam6 · 7) / 별관동 / 외곽
const Cam kCams[] = {{"c1", "정문 PTZ-01", "r-gate", 1023}, {"c2", "BulletCam1", "r-gate", 1023},
                     {"c3", "로비 DomeCam1", "r-lobby", 1023}, {"c4", "로비 DomeCam2", "r-lobby", 1023},
                     {"c6", "주차 BulletCam6", "r-park", 1023}, {"c7", "주차 BulletCam7", "r-park", 1023},
                     {"c8", "별관 BulletCam1", "r-annex", 1023}, {"c9", "외곽 PTZ-02", "r-out", 1}};

class Board {
 public:
  explicit Board(bool norec) : norec_(norec) {
    EXPECT_TRUE(http_.listen());
    EXPECT_TRUE(media_.listen());
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      json arr = json::array();
      for (const Cam& c : kCams) {
        json rec = {{"mode", "continuous"}, {"segment_seconds", 4}, {"cipher_suite", "ARIA256-GCM"}};
        if (std::string(c.id) == "c2") {  // 캔버스 BulletCam1 — "스케줄 07:00~"(그 전은 스케줄 외)
          rec["mode"] = "schedule";
          rec["schedule"]["week"] = json::array();
          for (int i = 0; i < 7; ++i) rec["schedule"]["week"].push_back("-------ccccccccccccccccc");
        }
        arr.push_back({{"id", c.id}, {"name", c.name}, {"region_id", c.region}, {"effective_perms", c.perms},
                       {"record_profile", "main"},
                       {"media_profiles", {{{"token", "main"}, {"codec", "H265"}, {"fps", 30}, {"gov", 30}}}},
                       {"recording", rec}});
      }
      return Response::json(200, arr);
    });
    http_.route("GET", "/api/v1/regions", [](const auto&) {
      return Response::json(200, json::array({{{"id", "r-main"}, {"name", "본관동"}, {"sort", 0}},
                                              {{"id", "r-gate"}, {"parent_id", "r-main"}, {"name", "정문"}, {"sort", 0}},
                                              {{"id", "r-lobby"}, {"parent_id", "r-main"}, {"name", "1층 로비"}, {"sort", 1}},
                                              {{"id", "r-park"}, {"name", "주차장"}, {"sort", 1}},
                                              {{"id", "r-annex"}, {"name", "별관동"}, {"sort", 2}},
                                              {{"id", "r-out"}, {"name", "외곽"}, {"sort", 3}}}));
    });
    http_.route("GET", "/api/v1/groups", [](const auto&) { return Response::json(200, json::array()); });
    http_.route(
        "GET", "/api/v1/events/",
        [](const auto&) {
          Response r;
          r.status = 200;
          r.headers.push_back({"Content-Type", "image/jpeg"});
          static const QByteArray png = thumbPng();
          r.body = png;
          return r;
        },
        true);
    http_.route("GET", "/api/v1/recordings/timeline", [this](const FakeHttpServer::Request& r) {
      if (hold_timeline_) {
        Response held = Response::json(200, {{"cameras", json::array()}});
        held.delay_ms = 60'000;  // 찍는 동안 '불러오는 중' 으로 남는다(시험이 끝나면 서버와 함께 버린다)
        return held;
      }
      const qint64 d0 = r.query.queryItemValue("from").toLongLong();
      auto m = [d0](double minutes) { return d0 + static_cast<qint64>(minutes * kMin); };
      const double now = (kNow - d0) / double(kMin);
      json cams = json::array();
      for (const QString& c : r.query.queryItemValue("cameras").split(',')) {
        json spans = json::array(), events = json::array(), forbidden = json::array(), elsewhere = json::array();
        auto ev = [&](double t, int sev, const char* type) { events.push_back({m(t), type, "e" + std::to_string(events.size()), sev}); };
        if (!norec_) {
          if (c == "c1") {
            spans = {{m(0), m(520), 1}, {m(548), m(now), 1}};
            for (auto [t, s] : {std::pair{61.0, 3}, {410.0, 2}, {731.0, 2}, {845.2, 3}, {866.0, 2}, {871.9, 2}})
              ev(t, s, s == 3 ? "intrusion" : "motion");
          } else if (c == "c2") {
            spans = {{m(420), m(now), 2}};
            for (auto [t, s] : {std::pair{455.0, 2}, {652.0, 1}, {868.3, 1}}) ev(t, s, s == 1 ? "io" : "motion");
          } else if (c == "c3") {
            spans = {{m(0), m(610), 1}, {m(623), m(now), 1}};
            elsewhere.push_back({m(610), m(623), "node-b"});
            for (auto [t, s] : {std::pair{610.0, 3}, {700.0, 2}, {852.0, 2}, {869.4, 1}}) ev(t, s, s == 1 ? "line" : "motion");
          } else if (c == "c6") {
            spans = {{m(360), m(now), 1}};
            forbidden.push_back({m(0), m(360)});
            for (double t : {480.0, 612.0, 810.0, 869.2, 871.2}) ev(t, 1, "line");
          }
        }
        cams.push_back({{"id", c.toStdString()}, {"spans", spans}, {"events", events}, {"forbidden", forbidden},
                        {"elsewhere", elsewhere}});
      }
      return Response::json(200, {{"cameras", cams}});
    });
    http_.route("GET", "/api/v1/recordings/calendar", [](const FakeHttpServer::Request&) {
      json days = json::object();
      const int ev[] = {3, 8, 2, 0, 5, 11, 4, 6, 9, 1, 0, 7, 12, 4, 3, 2, 6, 15, 5, 8, 4, 9, 37};
      for (int d = 1; d <= 23; ++d) {
        const QString key = QDate(2026, 10, d).toString(QStringLiteral("yyyy-MM-dd"));
        days[key.toStdString()] = {{"rec", d > 2 && d != 11}, {"events", d > 2 && d != 11 ? ev[d - 1] / 2 : 0},
                                   {"allowed", true}, {"purged", d <= 2}};
      }
      return Response::json(200, {{"days", days}});
    });
    rest_.setBaseUrl(http_.url());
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

  // 카메라마다 첫 I-frame 하나 — 그 프레임이 그려지면 타일 OSD · 지금 시각이 캔버스와 같은 14:32:07.240 에 머문다(재생 중)
  void feed(PlaybackPage* page, int cams) {
    static const auto frames = test::makeSampleStream(nvr::Codec::H264, 320, 180, 10, 5);
    for (int i = 0; i < cams; ++i) {
      const uint32_t sid = sub(1, static_cast<uint32_t>(i));
      media_.sendJson(proto::MsgType::StreamInfo, sid,
                      {{"stream_id", sid}, {"camera", page->engine()->cameras()[i].toStdString()}, {"parent_stream_id", 1},
                       {"codec", "h264"}, {"width", i == 0 ? 2560 : 1920}, {"height", i == 0 ? 1440 : 1080}, {"extradata", ""}});
      const proto::FrameMeta meta{kOpen, uint32_t{proto::kFrameKey}, nvr::Codec::H264};
      media_.sendRaw(FakeMediaServer::frameMessage(sid, meta, *frames[0].data));
    }
  }

  bool norec_ = false;
  bool hold_timeline_ = false;
  FakeHttpServer http_;
  FakeMediaServer media_;
  net::RestClient rest_;
};

void shoot(const QString& state, ui::Theme theme, const QString& dir) {
  ui::ThemeManager::instance().setTheme(theme);
  Board board(state == QLatin1String("norec"));
  board.hold_timeline_ = state == QLatin1String("loading");
  ui::MainWindow mw;
  mw.appBar()->setUser(QStringLiteral("admin"));
  mw.appBar()->setCrumb(QStringLiteral("관제센터 A"));
  // AppBar 리소스 값(캔버스: CPU 18 · GPU 31 · RAM 39 · 디스크 62 · NET) — 찍기용 가짜 측정값
  ResourceSnapshot res;
  res.scope = ResourceScope::ThisPc;
  for (auto [kind, pct] : {std::pair{ResourceKind::Cpu, 18.0}, {ResourceKind::Gpu, 31.0}, {ResourceKind::Ram, 39.0},
                           {ResourceKind::Disk, 62.0}, {ResourceKind::Net, 12.0}}) {
    ResourceMetric metric;
    metric.kind = kind;
    metric.percent = pct;
    res.metrics.push_back(metric);
  }
  mw.appBar()->setResources(res);
  // 공용 MainWindow 의 빈 기본 도크(dockLeft · dockRight)는 재생 작업 공간에 쓰이지 않는다 — 캔버스처럼 화면만 보이도록 닫는다.
  // (앱에서는 공용 부품이 작업 공간마다 도크를 감춰야 한다 — 공용 요청, 대조 기록 5절)
  mw.leftDock()->hide();
  mw.rightDock()->hide();
  auto* page = new PlaybackPage(board.deps());
  mw.setWorkspaceWidget(Workspace::Playback, page);
  mw.setWorkspace(Workspace::Playback);
  mw.resize(1440, 900);
  mw.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&mw));
  page->refreshCameras();
  ASSERT_TRUE(waitFor([&] { return page->findChild<QListWidget*>(QStringLiteral("S4-06-list"))->count() >= 6; }, 10000));
  const QDate day = state == QLatin1String("norec") ? QDate(2026, 10, 11) : kToday;
  const qint64 open = state == QLatin1String("norec") ? at(day, 14, 32, 7, 240) : kOpen;
  page->openAt({QStringLiteral("c1"), QStringLiteral("c2"), QStringLiteral("c3"), QStringLiteral("c6")}, open);
  if (state != QLatin1String("loading")) {
    ASSERT_TRUE(waitFor([&] { return page->timeline()->lanes().size() == 4; }, 10000));
    ASSERT_TRUE(waitFor([&] { return !board.media_.receivedOf(proto::MsgType::OpenPlayback).empty(); }, 10000));
    if (state != QLatin1String("norec")) {
      // 캔버스 평상 = 재생 중(주 단추 ❚❚ · 타일 머리 ▶ 1×) · 타일 OSD 14:32:07.240 — 프레임이 그려질 때까지 확인한다
      board.feed(page, 4);
      for (int i = 0; i < 4; ++i) {
        ASSERT_TRUE(waitFor([&] { return page->tile(i)->property("playState").toString() == QLatin1String("playing"); }, 10000))
            << "tile " << i << " " << page->tile(i)->property("playState").toString().toStdString();
        ASSERT_TRUE(waitFor([&] { return page->tile(i)->timeText() == QLatin1String("14:32:07.240"); }, 10000))
            << "tile " << i << " osd " << page->tile(i)->timeText().toStdString();
      }
      ASSERT_TRUE(page->engine()->playing());
      ASSERT_EQ(page->timeText(), QStringLiteral("14:32:07.240"));
      // 캔버스 첫 카드 = 고른 카드(ac 테두리 · sel) — 키보드로 첫 카드에 온 상태(Enter 를 누르기 전이라 이동은 없음)
      auto* cards = page->findChild<QListWidget*>(QStringLiteral("S4-14-list"));
      ASSERT_GT(cards->count(), 0);
      cards->setCurrentRow(0);
      ASSERT_TRUE(cards->itemWidget(cards->item(0))->property("selected").toBool());
      // 썸네일(가짜 스냅샷)이 붙을 때까지
      ASSERT_TRUE(waitFor([&] {
        for (int i = 0; i < std::min(cards->count(), 6); ++i)
          if (!cards->itemWidget(cards->item(i))->findChild<QLabel*>(QStringLiteral("S4-14-thumb"))->property("loaded").toBool())
            return false;
        return true;
      }, 10000));
    }
  } else {
    ASSERT_TRUE(waitFor([&] { return !board.http_.requests("GET", "/api/v1/recordings/timeline").isEmpty(); }, 10000));
  }
  // 레인 수가 바뀐 뒤 레이아웃이 따라올 때까지(레인 자리 4개)
  waitFor([&] { return page->timeline()->height() >= page->timeline()->canvas()->height(); }, 3000);
  QApplication::processEvents();
  QImage shot = mw.grab().toImage();
  if (state == QLatin1String("calendar")) {
    page->showCalendar();
    waitFor([&] { return page->calendar()->days().size() >= 20; }, 5000);
    QApplication::processEvents();
    const QImage cal = page->calendar()->grab().toImage();
    const QPoint p = mw.mapFromGlobal(page->calendar()->mapToGlobal(QPoint(0, 0)));
    QPainter painter(&shot);
    const qreal dpr = shot.devicePixelRatio();
    painter.drawImage(QPointF(p.x(), p.y()), cal);
    Q_UNUSED(dpr);
    page->calendar()->hide();
  }
  shot.save(dir + QStringLiteral("/playback-%1-%2.png").arg(state, ui::themeId(theme)));
  if (qEnvironmentVariableIsSet("NVR_GRAB_SIZES")) {  // 진단 — 창이 1440 보다 넓어지면 어느 구역의 최소 폭인지
    QFile f(dir + QStringLiteral("/sizes-%1.txt").arg(state));
    f.open(QIODevice::WriteOnly);
    QTextStream ts(&f);
    ts << "mw " << mw.width() << " min " << mw.minimumSizeHint().width() << " page " << page->width() << " min "
       << page->minimumSizeHint().width() << " lanes " << page->timeline()->lanes().size() << " tlh "
       << page->timeline()->height() << " canvas " << page->timeline()->canvas()->height() << "\n";
    for (QWidget* w : page->findChildren<QWidget*>())
      if (w->objectName().startsWith(QLatin1String("S4")) || w->objectName() == QLatin1String("timeline"))
        ts << w->objectName() << " " << w->width() << " min " << w->minimumSizeHint().width() << " minw " << w->minimumWidth()
           << "\n";
  }
}

}  // namespace

TEST(PlaybackGrab, Board) {
  const QString dir = qEnvironmentVariable("NVR_GRAB_DIR");
  if (dir.isEmpty()) GTEST_SKIP() << "NVR_GRAB_DIR 가 없으면 찍지 않는다";
  test::tempDataDir();
  // offscreen 플랫폼에는 시스템 글꼴 목록이 없다 — 앱 글꼴의 대체 순서에 있는 글꼴을 직접 올린다(찍기 전용)
  const QString fonts = qEnvironmentVariable("WINDIR", QStringLiteral("C:/Windows")) + QStringLiteral("/Fonts/");
  for (const char* f : {"malgun.ttf", "malgunbd.ttf", "segoeui.ttf", "segoeuib.ttf", "consola.ttf", "seguisym.ttf"})
    QFontDatabase::addApplicationFont(fonts + QString::fromLatin1(f));
  for (const char* state : {"normal", "loading", "norec", "calendar"}) shoot(QString::fromLatin1(state), ui::Theme::Dark, dir);
  shoot(QStringLiteral("normal"), ui::Theme::Light, dir);
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}
