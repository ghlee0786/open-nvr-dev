// S1 라이브 작업 공간 대조용 grab — 와이어프레임(Main.dc.html)과 같은 가짜 데이터(탭 4개 · 카메라 11대 · 이벤트 6건 ·
// 노드 둘 · 지역 순서 · 그룹)로 주 창 전체를 1440×900 에 띄워 상태마다 PNG 를 남긴다.
// 늘 돈다(평소 검사에서도) — 상태마다 화면 구조를 단언하고, 그림은 NVR_GRAB_DIR(없으면 임시 폴더)에 남긴다.
//   그림을 비교하려면 NVR_GRAB_DIR 과 QT_QPA_FONTDIR=C:\Windows\Fonts(offscreen 한글)를 주고 ctest -R LiveGrab 뒤
//   scripts/e2e-compare.ps1 -Board S1 -Client <png> 로 캔버스와 나란히 놓는다.
// 기다림은 모두 조건 대기다(그릴 내용이 다 왔는지 — 이벤트 6건 · 트리 · 상태 표시줄 · 타일 영상 · 이벤트 테두리).
// 남기는 파일: live-base · live-switching · live-done · live-empty · live-toast · live-memo · live-lock · live-lock-open ·
//   live-light (.png)
#include <QApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QTabBar>
#include <QTest>
#include <QToolBar>
#include <QToolButton>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "memory_layout_remote.h"
#include "net/rest_client.h"
#include "screens/installers.h"
#include "screens/live/alarm_memo.h"
#include "screens/live/event_panel.h"
#include "screens/live/failover_banner.h"
#include "screens/live/live_lock_band.h"
#include "screens/live/live_page.h"
#include "screens/live/live_presets.h"
#include "screens/live/live_screen.h"
#include "screens/live/live_status.h"
#include "screens/live/live_timeline.h"
#include "screens/live/ptz_panel.h"
#include "screens/screen_host.h"
#include "ui/app_bar.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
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

constexpr int kWaitMs = 10000;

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
    if (dir.isEmpty()) dir = test::tempDataDir() + QStringLiteral("/live-grab");
    QDir().mkpath(dir);
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(server.listen());
    routes();
    rest.setBaseUrl(server.url());
    actions::registerDefaults(registry);
    buildLayout();
    // 레이아웃 동기화(탭 바 "자동 저장됨 · 저장 대기 n건") — 서버 판 = 지금 판
    sync = std::make_unique<layout::LayoutSync>(&model, &remote, test::tempDataDir() + QStringLiteral("/grab-layout.json"));
    sync->setDebounceMs(0);
    remote.seed(layout::toJson(model.layout()));
    sync->start();
    ASSERT_TRUE(test::waitUntil([&] { return remote.fetches() > 0 && !sync->dirty(); }, kWaitMs));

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
    const screens::ScreenContext ctx{nullptr, &rest, &model, sync.get(), &registry, &window, nullptr, nullptr, &host};
    screens::installCameraTree(ctx);
    screens::installLogin(ctx);  // 조작 잠금 덮개(S1-18)는 login 모듈 — 라이브 화면이 그 띠를 캔버스 모양으로 맞춘다
    screen = new LiveScreen(ctx, page, page);
    for (const actions::ActionDef& d : registry.all()) window.addAction(registry.action(d.id));
    registry.setActiveScopes({actions::Scope::Grid, actions::Scope::Live});
    // 세션이 없는 조립 — 노드 · 수신 상태는 캔버스 처음 상태(평상)로 맞춘다. 제목은 조립(AppController)이 쓰는 꼴 그대로.
    window.appBar()->setTitle(QStringLiteral("Open NVR — admin"));
    screen->events()->setReceiving(true);
    screen->status()->setNode(QStringLiteral("NODE-A"));
    screen->status()->setPeer(QStringLiteral("NODE-B"), QStringLiteral("standby"));
    screen->status()->setHealth(health());

    window.resize(1440, 900);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    ASSERT_TRUE(test::waitUntil([&] { return screen->events()->events().size() == 6; }, kWaitMs));
    ASSERT_TRUE(test::waitUntil([&] { return screen->cameraName(QStringLiteral("ptz1")) == QStringLiteral("정문 PTZ-01"); }, kWaitMs));
    // 큰 칸(정문 PTZ-01)을 골라 PTZ 패널을 채운다
    if (gridview::GridView* g = page->activeGrid()) g->selectCell(0, 0);
    ASSERT_TRUE(ptzReady());
  }

  json health() const {
    return {{"cameras", 48}, {"connected", 46}, {"recording", 45}, {"role", "active"}, {"kcrypto_state", "APPROVED"},
            {"replication", {{"lag_ms", 400}}},
            {"volumes", {{{"id", "F:"}, {"path", "F:"}, {"used_pct", 88}, {"retention_days", 41}}}}};
  }

  void routes() {
    server.route("GET", "/api/v1/cameras", [](const auto&) {
      json out = json::array();
      for (const Cam& c : kCams) {
        const std::string id = c.id;
        json cam = {{"id", c.id}, {"name", c.name}, {"host", "10.0.0.1"}, {"region_id", c.region}, {"effective_perms", 1023},
                    {"recording_state", id == "d4" || id == "b9" ? "not_recording" : "recording"}};
        if (id == "ptz1") cam["capabilities"] = {{"ptz", json::object()}};
        out.push_back(cam);
      }
      return Response::json(200, out);
    });
    // 캔버스 트리 순서(sort): 본관동(정문 · 1층 로비 · 2층 복도) · 별관동 · 주차장 · 외곽(후문)
    server.route("GET", "/api/v1/regions", [](const auto&) {
      return Response::json(200, json::parse(R"([
        {"id":"main","name":"본관동","sort":0},{"id":"gate","name":"정문","parent_id":"main","sort":0},
        {"id":"r101","name":"101호","parent_id":"gate","sort":0},{"id":"lobby","name":"1층 로비","parent_id":"main","sort":1},
        {"id":"hall2","name":"2층 복도","parent_id":"main","sort":2},{"id":"annex","name":"별관동","sort":1},
        {"id":"parking","name":"주차장","sort":2},{"id":"outer","name":"외곽","sort":3},
        {"id":"back","name":"후문","parent_id":"outer","sort":0}])"));
    });
    server.route("GET", "/api/v1/groups", [](const auto&) {
      return Response::json(200, json::parse(R"([
        {"id":"g1","name":"Group1 · 정문 감시","sort":0,"members":["ptz1","b1","b5"]},
        {"id":"g2","name":"Group2 · 주차 관제","sort":1,"members":["b6","b7","d8"]},
        {"id":"g3","name":"야간 순찰","sort":2,"members":["d1","d2","d3","d4","b9"]}])"));
    });
    server.route("GET", "/api/v1/cameras/", [](const FakeHttpServer::Request& req) {
      const std::string id = req.path.section(QLatin1Char('/'), -2, -2).toStdString();
      if (req.path.endsWith(QLatin1String("/ptz")))
        return Response::json(200, {{"presets", {{{"token", "1"}, {"name", "1 정문 전경"}}, {{"token", "2"}, {"name", "2 차단기"}}}},
                                    {"controller", nullptr}, {"locked", false}});
      // 진단: 복도 DomeCam4 = 연결됐지만 녹화 안 됨(○), 후문 = 다시 붙는 중(끊김)
      const char* rec = id == "d4" ? "idle" : id == "b9" ? "backoff" : "streaming";
      const char* live = id == "b9" ? "backoff" : "streaming";
      return Response::json(200, {{"camera_id", id}, {"channels", {{"record", {{"state", rec}}}, {"live", {{"state", live}}}}}});
    }, true);
    // 서버처럼 acked · severity 거르기(카메라 트리의 알람 = 확인 안 된 심각 이벤트)
    server.route("GET", "/api/v1/events", [this](const FakeHttpServer::Request& r) {
      json out = json::array();
      const QString acked = r.query.queryItemValue(QStringLiteral("acked"));
      const QString sev = r.query.queryItemValue(QStringLiteral("severity"));
      for (const json& e : events()) {
        if (acked == QLatin1String("false") && e.contains("acked_us")) continue;
        if (!sev.isEmpty() && e["severity"].get<int>() < sev.toInt()) continue;
        out.push_back(e);
      }
      return Response::json(200, {{"events", out}});
    });
    server.route("GET", "/api/v1/system/health", [this](const auto&) { return Response::json(200, health()); });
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

  // 큰 칸(정문 PTZ-01)을 고르고 PTZ 패널이 서버 응답(프리셋 · 제어자)을 받을 때까지
  bool ptzReady() {
    if (gridview::GridView* g = page->activeGrid()) g->selectCell(0, 0);
    return test::waitUntil([&] { return screen->ptz()->state()->state() == ui::kit::ScreenState::State::Ready; }, kWaitMs);
  }
  static QString text(QWidget* root, const char* name) {
    auto* l = root ? root->findChild<QLabel*>(QString::fromLatin1(name)) : nullptr;
    return l ? l->text() : QString();
  }
  gridview::TileWidget* tileOf(const QString& camera) const {
    if (gridview::GridView* g = page->activeGrid())
      for (gridview::TileWidget* t : g->tiles())
        if (t->camera() == camera) return t;
    return nullptr;
  }
  // 활성 그리드의 영상이 다 붙고 상태 표시줄이 그 타일을 셌다
  bool gridReady() const {
    gridview::GridView* g = page->activeGrid();
    if (!g) return false;
    int placed = 0;
    for (gridview::TileWidget* t : g->tiles()) {
      if (t->camera().isEmpty()) continue;
      ++placed;
      if (!t->handle()) return false;
    }
    return placed == 0 || text(screen->status(), "S1-16-decoder") != QStringLiteral("디코더 —");
  }

  void save(const QString& name) {
    ASSERT_TRUE(test::waitUntil([&] { return gridReady(); }, kWaitMs)) << name.toStdString();
    QApplication::processEvents();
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
  test::MemoryLayoutRemote remote;
  std::unique_ptr<layout::LayoutSync> sync;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  LivePage* page = nullptr;
  LiveScreen* screen = nullptr;
};

}  // namespace

TEST_F(LiveGrab, States) {
  // 평상 — 이벤트 타일(로비 DomeCam1)은 테두리가 켜진 쪽에서, 트리 · 상태 표시줄 · 탭 바 저장 글이 다 온 뒤
  gridview::TileWidget* d1 = tileOf(QStringLiteral("d1"));
  ASSERT_NE(d1, nullptr);
  ASSERT_TRUE(test::waitUntil([&] { return d1->eventBorderShown(); }, kWaitMs));
  ASSERT_TRUE(test::waitUntil([&] { return text(screen->status(), "S1-16-connected").contains(QStringLiteral("46/48")); }, kWaitMs));
  EXPECT_TRUE(text(screen->status(), "S1-16-peer").contains(QStringLiteral("NODE-B Standby · 지연 0.4초")));
  EXPECT_TRUE(page->statusText().startsWith(QStringLiteral("자동 저장됨 ")));
  EXPECT_FALSE(screen->timeline()->expanded());  // 캔버스에 없는 아래 타임라인은 머리 줄만
  EXPECT_EQ(window.findChild<QToolButton*>(QStringLiteral("S1-14-close")), nullptr);
  ASSERT_TRUE(test::waitUntil([&] { return tileOf(QStringLiteral("ptz1"))->recordingState() == gridview::RecordingState::Recording; }, kWaitMs));
  save(QStringLiteral("live-base"));

  // 서버 전환 중 — 올리지 못한 레이아웃 1건(캔버스 "저장 대기 1건 · 전환 뒤 전송")
  remote.setOnline(false);
  screen->banner()->startSwitching(QStringLiteral("NODE-B"));
  model.setTabDwell(qs(model.layout().tabs[1].id), 16);
  ASSERT_TRUE(test::waitUntil([&] { return page->statusText() == QStringLiteral("저장 대기 1건 · 전환 뒤 전송"); }, kWaitMs));
  EXPECT_EQ(tileOf(QStringLiteral("ptz1"))->recordingState(), gridview::RecordingState::Unknown);
  save(QStringLiteral("live-switching"));
  // 전환됨 — 새 노드 recording_state 로 ● REC 가 돌아온다
  screen->banner()->finish(QStringLiteral("NODE-B"));
  ASSERT_TRUE(test::waitUntil([&] { return tileOf(QStringLiteral("ptz1"))->recordingState() == gridview::RecordingState::Recording; }, kWaitMs));
  EXPECT_EQ(tileOf(QStringLiteral("d4"))->recordingState(), gridview::RecordingState::NotRecording);
  // 새 노드에 붙으면 보류한 레이아웃을 올린다 — 캔버스 전환됨의 "자동 저장됨"
  remote.setOnline(true);
  ASSERT_TRUE(test::waitUntil([&] { return !sync->dirty() && page->statusText().startsWith(QStringLiteral("자동 저장됨 ")); }, kWaitMs));
  save(QStringLiteral("live-done"));
  screen->banner()->dismiss();

  // 빈 탭 → [탭 닫기] → 첫 탭 · 되돌리기 토스트(그리드 아래 가운데)
  page->findChild<QToolButton*>(QStringLiteral("S1-09-new"))->click();
  ASSERT_NE(page->activeGrid(), nullptr);
  QWidget* empty = page->activeGrid()->findChild<QWidget*>(QStringLiteral("S1-13"));
  ASSERT_TRUE(test::waitUntil([&] { return empty && empty->isVisible(); }, kWaitMs));
  EXPECT_NE(empty->findChild<QLabel*>(QStringLiteral("S1-13-icon")), nullptr);
  auto* saved = page->findChild<QLabel*>(QStringLiteral("S1-09-status"));
  ASSERT_TRUE(test::waitUntil([&] { return saved->width() >= saved->sizeHint().width(); }, kWaitMs));  // 글이 잘리지 않는다
  save(QStringLiteral("live-empty"));
  page->activeGrid()->findChild<QPushButton*>(QStringLiteral("S1-13-close"))->click();
  EXPECT_EQ(model.layout().active_tab, model.layout().tabs.front().id);
  ASSERT_NE(screen->lastUndo(), nullptr);
  EXPECT_EQ(screen->lastUndo()->x(), (page->width() - screen->lastUndo()->width()) / 2);
  ASSERT_TRUE(ptzReady());  // 캔버스는 첫 칸이 골라진 채다
  save(QStringLiteral("live-toast"));
  if (ui::kit::Toast* t = screen->lastUndo()) t->dismiss();

  // 알람 조치 메모(S1-19) — 알람에 연결된 '연결 끊김' 의 [확인], 주 창 위 어두운 막
  screen->events()->acknowledge(QStringLiteral("e2"));
  ASSERT_NE(screen->memo(), nullptr);
  ASSERT_NE(screen->memoScrim(), nullptr);
  save(QStringLiteral("live-memo"));
  if (AlarmMemoDialog* memo = screen->memo()) memo->reject();
  ASSERT_TRUE(test::waitUntil([&] { return screen->memoScrim() == nullptr; }, kWaitMs));

  // 조작 잠금(S1-18) — 띠가 도구줄을 밀어 내고 [잠금 해제] 만, 도구줄 · 탭 · 트리 · PTZ 흐림
  host.invoke(QStringLiteral("session.controlLock"), {{QStringLiteral("on"), true}});
  ASSERT_TRUE(screen->controlLocked());
  ASSERT_NE(screen->lockBand(), nullptr);
  ASSERT_TRUE(test::waitUntil([&] { return screen->lockBand()->spacer()->isVisible(); }, kWaitMs));
  EXPECT_FALSE(window.findChild<QLineEdit*>(QStringLiteral("S1-18-password"))->isVisible());
  save(QStringLiteral("live-lock"));
  screen->lockBand()->openUnlock();
  EXPECT_TRUE(window.findChild<QLineEdit*>(QStringLiteral("S1-18-password"))->isVisible());
  save(QStringLiteral("live-lock-open"));
  // 해제(서버 비밀번호 확인)는 LiveHandlersWithLogin 이 실제 길로 본다 — 여기서는 덮개를 거둔다
  delete host.findChild<QObject*>(QStringLiteral("lockManager"));
  ASSERT_TRUE(test::waitUntil([&] { return !screen->controlLocked(); }, kWaitMs));

  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  save(QStringLiteral("live-light"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}
