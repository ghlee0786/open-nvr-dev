// S1 라이브 작업 공간 대조용 grab — 와이어프레임(Main.dc.html)과 같은 가짜 데이터(탭 4개 · 카메라 11대 · 이벤트 6건 ·
// 노드 둘)로 주 창 전체를 1440×900 에 띄워 상태마다 PNG 를 남긴다. NVR_GRAB_DIR 이 없으면 건너뛴다(평소 검사에서는 돌지 않는다).
//   ctest -R LiveGrab 으로 돌리고(QT_QPA_PLATFORM=offscreen), scripts/e2e-compare.ps1 -Board S1 -Client <png> 로 캔버스와 나란히 놓는다.
// 남기는 파일: live-base · live-switching · live-done · live-empty · live-toast · live-memo · live-lock · live-light (.png)
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QDialog>
#include <QDockWidget>
#include <QPainter>
#include <QPushButton>
#include <QTabBar>
#include <QTest>
#include <QToolButton>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "layout/layout_model.h"
#include "net/rest_client.h"
#include "screens/installers.h"
#include "screens/live/alarm_memo.h"
#include "screens/live/event_panel.h"
#include "screens/live/failover_banner.h"
#include "screens/live/live_page.h"
#include "screens/live/live_presets.h"
#include "screens/live/live_screen.h"
#include "screens/live/live_status.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/toast.h"
#include "ui/main_window.h"
#include "ui/theme.h"
#include "video/video_frame.h"

using namespace nvr::client;
using namespace nvr::client::screens::live;
using nlohmann::json;
using test::FakeHttpServer;
using Response = FakeHttpServer::Response;

namespace {

struct Cam {
  const char* id;
  const char* name;
  const char* region;
  int scene;  // 영상 바탕 밝기 단계(장면 흉내)
};

// 캔버스 cams 와 같은 이름 · 순서
const Cam kCams[] = {{"ptz1", "정문 PTZ-01", "gate", 0},     {"b1", "BulletCam1", "r101", 1},
                     {"d3", "DomeCam3", "r101", 1},          {"d1", "로비 DomeCam1", "lobby", 2},
                     {"d2", "로비 DomeCam2", "lobby", 2},    {"d4", "복도 DomeCam4", "hall2", 3},
                     {"b5", "별관 BulletCam5", "annex", 0}, {"b6", "주차 BulletCam6", "parking", 4},
                     {"b7", "주차 BulletCam7", "parking", 4}, {"d8", "지하 DomeCam8", "parking", 4},
                     {"b9", "후문 BulletCam9", "back", 0}};

QString camName(const QString& id) {
  for (const Cam& c : kCams)
    if (id == QLatin1String(c.id)) return QString::fromUtf8(c.name);
  return id;
}

// 어두운 장면 흉내 — 위아래 두 톤 + 소실선. 실제 영상이 아니어도 '영상이 들어오는' 타일(T1)로 그려진다.
std::shared_ptr<const video::VideoFrame> sceneFrame(int scene) {
  QImage img(320, 180, QImage::Format_ARGB32);
  QPainter g(&img);
  const int base = 16 + scene;
  g.fillRect(img.rect(), QColor(base, base + 6, base + 13));
  g.fillRect(QRect(0, 70 + scene * 4, 320, 180), QColor(base + 3, base + 10, base + 18));
  g.setPen(QColor(34, 44, 56));
  for (int x : {0, 90, 230, 320}) g.drawLine(160, 70 + scene * 4, x, 180);
  g.fillRect(QRect(40 + scene * 30, 90, 90, 30), QColor(26, 34, 44));
  g.end();
  auto f = std::make_shared<video::VideoFrame>();
  f->width = img.width();
  f->height = img.height();
  f->format = video::VideoFrame::Format::BGRA;
  f->planes[0] = QByteArray(reinterpret_cast<const char*>(img.constBits()), static_cast<int>(img.sizeInBytes()));
  f->strides[0] = static_cast<int>(img.bytesPerLine());
  f->ts_us = QDateTime::currentMSecsSinceEpoch() * 1000;
  return f;
}

class LiveGrab : public ::testing::Test {
 protected:
  void SetUp() override {
    dir = qEnvironmentVariable("NVR_GRAB_DIR");
    if (dir.isEmpty()) GTEST_SKIP() << "NVR_GRAB_DIR 이 없다 — 대조 grab 은 건너뛴다";
    QDir().mkpath(dir);
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(server.listen());
    routes();
    rest.setBaseUrl(server.url());
    actions::registerDefaults(registry);
    buildLayout();

    page = new LivePage(&model, [this](const QString& tab) { return makeGrid(tab); }, [](const QString&) { return false; });
    host.setWorkspacePage(Workspace::Live, page);
    const auto refresh = [this] {
      page->refreshTabs();
      page->showActiveTab();
    };
    QObject::connect(&model, &layout::LayoutModel::tabsChanged, page, refresh);
    QObject::connect(&model, &layout::LayoutModel::activeTabChanged, page, refresh);
    QObject::connect(&model, &layout::LayoutModel::replaced, page, refresh);
    page->refreshTabs();
    page->showActiveTab();
    host.addToolWindow(QStringLiteral("health"), QStringLiteral("시스템 상태"), [] { return new QWidget; });
    const screens::ScreenContext ctx{nullptr, &rest, &model, nullptr, &registry, &window, nullptr, nullptr, &host};
    screens::installCameraTree(ctx);
    screens::installLogin(ctx);  // 조작 잠금 덮개(S1-18)는 login 모듈 — 라이브 화면이 그 잠금에 반응하는 것까지 본다
    screen = new LiveScreen(ctx, page, page);
    for (const actions::ActionDef& d : registry.all()) window.addAction(registry.action(d.id));
    registry.setActiveScopes({actions::Scope::Grid, actions::Scope::Live});
    // 세션이 없는 조립 — 노드 · 수신 상태는 캔버스 처음 상태(평상)로 맞춘다
    screen->events()->setReceiving(true);
    screen->status()->setNode(QStringLiteral("NODE-A"));
    screen->status()->setPeer(QStringLiteral("NODE-B"), QStringLiteral("standby"));

    window.resize(1440, 900);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    ASSERT_TRUE(test::waitFor([&] { return screen->events()->events().size() == 6; }, 10000));
    ASSERT_TRUE(test::waitFor([&] { return screen->cameraName(QStringLiteral("ptz1")) == QStringLiteral("정문 PTZ-01"); }, 10000));
    // 큰 칸(정문 PTZ-01)을 골라 PTZ 패널을 채운다
    if (gridview::GridView* g = page->activeGrid()) g->selectCell(0, 0);
    test::waitFor([&] { return false; }, 1200);  // 트리 · 상태(1초 주기) · 타임라인 응답을 받아 그릴 시간(판정이 아니라 그림이 목적이다)
  }

  void routes() {
    server.route("GET", "/api/v1/cameras", [](const auto&) {
      json out = json::array();
      for (const Cam& c : kCams)
        out.push_back({{"id", c.id}, {"name", c.name}, {"host", "10.0.0.1"}, {"region_id", c.region}, {"effective_perms", 1023}});
      return Response::json(200, out);
    });
    server.route("GET", "/api/v1/regions", [](const auto&) {
      return Response::json(200, json::parse(R"([
        {"id":"main","name":"본관동"},{"id":"gate","name":"정문","parent_id":"main"},{"id":"r101","name":"101호","parent_id":"gate"},
        {"id":"lobby","name":"1층 로비","parent_id":"main"},{"id":"hall2","name":"2층 복도","parent_id":"main"},
        {"id":"annex","name":"별관동"},{"id":"parking","name":"주차장"},{"id":"outer","name":"외곽"},{"id":"back","name":"후문","parent_id":"outer"}])"));
    });
    server.route("GET", "/api/v1/groups", [](const auto&) { return Response::json(200, json::array()); });
    server.route("GET", "/api/v1/cameras/", [](const FakeHttpServer::Request& req) {
      const std::string id = req.path.section(QLatin1Char('/'), -2, -2).toStdString();
      if (req.path.endsWith(QLatin1String("/ptz")))
        return Response::json(200, {{"presets", {{{"token", "1"}, {"name", "1 정문 전경"}}, {{"token", "2"}, {"name", "2 차단기"}}}}});
      const char* rec = id == "d4" ? "idle" : id == "b9" ? "backoff" : "streaming";
      return Response::json(200, {{"camera_id", id}, {"channels", {{"record", {{"state", rec}}}, {"live", {{"state", "idle"}}}}}});
    }, true);
    server.route("GET", "/api/v1/events", [this](const auto&) { return Response::json(200, {{"events", events()}}); });
    server.route("GET", "/api/v1/system/health", [](const auto&) {
      return Response::json(200, {{"cameras", 48}, {"recording", 45}, {"role", "active"}, {"kcrypto_state", "APPROVED"},
                                  {"volumes", {{{"id", "F:"}, {"path", "F:"}, {"used_pct", 88}, {"retention_days", 41}}}}});
    });
    server.route("GET", "/api/v1/recordings/timeline", [](const FakeHttpServer::Request& r) {
      const qint64 from = r.query.queryItemValue(QStringLiteral("from")).toLongLong();
      const qint64 to = r.query.queryItemValue(QStringLiteral("to")).toLongLong();
      json cams = json::array();
      for (const QString& c : r.query.queryItemValue(QStringLiteral("cameras")).split(QLatin1Char(',')))
        cams.push_back({{"id", ss(c)}, {"spans", {{from, std::max(from, to - 60'000'000), 1}}}, {"events", json::array()}});
      return Response::json(200, {{"cameras", cams}});
    });
  }

  json events() const {
    const qint64 now = QDateTime::currentMSecsSinceEpoch() * 1000;
    const auto ev = [now](const char* id, const char* cam, const char* type, int sev, qint64 ago_s, bool acked, const char* alarm) {
      json e = {{"id", id}, {"camera_id", cam}, {"type", type}, {"severity", sev}, {"start_us", now - ago_s * 1'000'000}};
      if (acked) e["acked_us"] = now;
      if (alarm[0]) e["data"] = {{"alarm_id", alarm}};
      return e;
    };
    // 캔버스 evDefs 와 같은 순서 · 심각도(◆ 3 · ▲ 2 · ● 1)
    return json::array({ev("e1", "d1", "motion", 2, 2, false, ""), ev("e2", "b9", "camera_offline", 3, 17, false, "al2"),
                        ev("e3", "b6", "line_crossing", 1, 176, false, ""), ev("e4", "ptz1", "intrusion", 3, 269, true, "al4"),
                        ev("e5", "b5", "disk", 2, 727, true, ""), ev("e6", "b5", "io", 1, 1224, true, "")});
  }

  void buildLayout() {
    const auto fill = [this](const QString& tab, const QStringList& cams) {
      int i = 0;
      for (const layout::Cell& c : model.tab(tab)->grid.cells)
        if (i < cams.size()) model.setCellCamera(tab, c.r, c.c, cams[i++]);
    };
    const QString t1 = model.addTab(QStringLiteral("정문 감시"));
    applyGridPreset(&model, t1, QStringLiteral("4x4m"));
    fill(t1, {"ptz1", "b1", "d3", "d1", "d2", "d4", "b5", "b6", "b7", "b9"});
    for (const char* name : {"주차장", "본관 1층", "야간 순찰"}) {
      const QString t = model.addTab(QString::fromUtf8(name));
      applyGridPreset(&model, t, QStringLiteral("3x3"));
      fill(t, {"b6", "b7", "d8", "ptz1", "b5", "b9", "b1", "d1", "d2"});
    }
    model.setActiveTab(t1);
  }

  gridview::GridView* makeGrid(const QString& tab) {
    auto* g = new gridview::GridView(&model, tab, nullptr);
    g->setCameraInfo([](const QString& c) { return gridview::CameraLabel{camName(c), {}}; });
    for (const Cam& c : kCams) g->setRecording(QString::fromLatin1(c.id), QLatin1String(c.id) != QLatin1String("d4"));
    g->flashEvent(QStringLiteral("d1"), QStringLiteral("모션"), QDateTime::currentMSecsSinceEpoch() * 1000);
    QTimer::singleShot(0, g, [g] { feed(g); });
    return g;
  }

  // 가짜 라이브 — 칸마다 핸들을 붙이고 장면 한 장을 넣는다. 후문은 다시 붙는 중(T4).
  static void feed(gridview::GridView* g) {
    for (gridview::TileWidget* t : g->tiles()) {
      if (t->camera().isEmpty() || t->handle()) continue;
      auto* h = new gridview::LiveHandle(t);
      gridview::LiveStatus s;
      s.video_size = QSize(640, 360);
      s.fps = 15;
      int scene = 0;
      for (const Cam& c : kCams)
        if (t->camera() == QLatin1String(c.id)) scene = c.scene;
      if (t->camera() == QLatin1String("b9")) {
        s.conn = gridview::LiveStatus::Conn::Reconnecting;
        s.attempt = 3;
        s.reason = QStringLiteral("network");
      } else {
        s.conn = gridview::LiveStatus::Conn::Live;
        h->pipeline()->slot()->put(sceneFrame(scene));
      }
      t->setHandle(h);
      h->setStatus(s);
    }
  }

  void save(const QString& name) {
    QApplication::processEvents();
    test::waitFor([&] { return false; }, 150);
    QImage img = window.grab().toImage();
    // 대화 상자(S1-19)는 따로 뜬 창이다 — 주 창 위 같은 자리에 겹쳐 그린다
    QPainter g(&img);
    for (QWidget* w : QApplication::topLevelWidgets())
      if (w != &window && w->isVisible() && qobject_cast<QDialog*>(w))
        g.drawPixmap(w->geometry().topLeft() - window.geometry().topLeft(), w->grab());
    g.end();
    ASSERT_TRUE(img.save(dir + QLatin1Char('/') + name + QStringLiteral(".png"))) << name.toStdString();
  }

  QString dir;
  FakeHttpServer server;
  net::RestClient rest;
  layout::LayoutModel model;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  LivePage* page = nullptr;
  LiveScreen* screen = nullptr;
};

}  // namespace

TEST_F(LiveGrab, States) {
  save(QStringLiteral("live-base"));

  // 서버 전환 중 → 전환됨
  screen->banner()->startSwitching(QStringLiteral("NODE-B"));
  save(QStringLiteral("live-switching"));
  screen->banner()->finish(QStringLiteral("NODE-B"));
  save(QStringLiteral("live-done"));
  screen->banner()->dismiss();

  // 빈 탭 → [탭 닫기] → 되돌리기 토스트
  page->findChild<QToolButton*>(QStringLiteral("S1-09-new"))->click();
  save(QStringLiteral("live-empty"));
  if (gridview::GridView* g = page->activeGrid())
    if (auto* close = g->findChild<QPushButton*>(QStringLiteral("S1-13-close"))) close->click();
  save(QStringLiteral("live-toast"));
  if (ui::kit::Toast* t = screen->lastUndo()) t->dismiss();
  model.setActiveTab(qs(model.layout().tabs.front().id));  // 캔버스 closeTab = 첫 탭으로
  if (gridview::GridView* g = page->activeGrid()) g->selectCell(0, 0);

  // 알람 조치 메모(S1-19) — 알람에 연결된 '연결 끊김' 의 [확인]
  screen->events()->acknowledge(QStringLiteral("e2"));
  save(QStringLiteral("live-memo"));
  if (AlarmMemoDialog* memo = screen->memo()) memo->reject();

  // 조작 잠금(S1-18) — 화면 쪽 반응(도구줄 · 탭 · PTZ 흐림, [확인] → 잠김)
  host.invoke(QStringLiteral("session.controlLock"), {{QStringLiteral("on"), true}});
  ASSERT_TRUE(screen->controlLocked());
  save(QStringLiteral("live-lock"));
  delete host.findChild<QObject*>(QStringLiteral("lockManager"));  // 덮개가 사라지면 화면도 풀린다
  ASSERT_TRUE(test::waitFor([&] { return !screen->controlLocked(); }));

  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  save(QStringLiteral("live-light"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}
