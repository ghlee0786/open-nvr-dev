// 카메라 트리(S1-08) 와이어프레임 대조용 화면 — Main.dc.html 왼쪽 트리와 같은 데이터(본관동 › 정문 · 101호 · 102호 ·
// 1층 로비 · 2층 복도 / 별관동 / 주차장 / 외곽 › 후문)를 가짜 서버(listen(0))로 띄워 1440×900 주 창에 꽂는다.
// NVR_GRAB_DIR 이 있으면 지역 · 그룹 · 전체 · 서버 전환 중 · 조작 잠금 장면을 PNG 로 남긴다(scripts/e2e-compare.ps1 로
// 캔버스와 나란히 본다). 없으면 그림은 남기지 않고 장면마다 모양 단언만 한다. 비동기는 모두 조건 대기.
#include <QApplication>
#include <QDockWidget>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTest>
#include <QToolButton>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "screens/camera_tree/camera_tree.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::camera_tree;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
using Response = FakeHttpServer::Response;

namespace {

constexpr int kWait = 15000;

// 캔버스 Main.dc.html 의 trees.region · group · all 과 같은 카메라 · 상태
const char* kCameras = R"([
  {"id":"ptz1","name":"정문 PTZ-01","host":"10.0.0.1","model":"P3245","region_id":"gate","effective_perms":1023,"capabilities":{"ptz":{}}},
  {"id":"b1","name":"BulletCam1","host":"10.0.0.2","model":"M2026","region_id":"r101","effective_perms":1023},
  {"id":"d3","name":"DomeCam3","host":"10.0.0.3","model":"Q3538","region_id":"r102","effective_perms":1023},
  {"id":"d1","name":"로비 DomeCam1","host":"10.0.1.1","model":"Q3538","region_id":"lobby","effective_perms":1023},
  {"id":"d2","name":"로비 DomeCam2","host":"10.0.1.2","model":"Q3538","region_id":"lobby","effective_perms":1023},
  {"id":"d4","name":"복도 DomeCam4","host":"10.0.1.4","model":"Q3538","region_id":"hall2","effective_perms":1023},
  {"id":"b5","name":"별관 BulletCam5","host":"10.0.2.5","model":"M2026","region_id":"annex","effective_perms":1023},
  {"id":"b6","name":"주차 BulletCam6","host":"10.0.3.6","model":"M2026","region_id":"parking","effective_perms":1023},
  {"id":"b7","name":"주차 BulletCam7","host":"10.0.3.7","model":"M2026","region_id":"parking","effective_perms":1023},
  {"id":"d8","name":"지하 DomeCam8","host":"10.0.3.8","model":"Q3538","region_id":"parking","effective_perms":1023},
  {"id":"b9","name":"후문 BulletCam9","host":"10.0.4.9","model":"M2026","region_id":"back","effective_perms":1023}
])";

const char* kRegions = R"([
  {"id":"main","name":"본관동","sort":0},
  {"id":"gate","parent_id":"main","name":"정문","sort":0},
  {"id":"r101","parent_id":"gate","name":"101호","sort":0},
  {"id":"r102","parent_id":"gate","name":"102호","sort":1},
  {"id":"lobby","parent_id":"main","name":"1층 로비","sort":1},
  {"id":"hall2","parent_id":"main","name":"2층 복도","sort":2},
  {"id":"annex","name":"별관동","sort":1},
  {"id":"parking","name":"주차장","sort":2},
  {"id":"outer","name":"외곽","sort":3},
  {"id":"back","parent_id":"outer","name":"후문","sort":0}
])";

const char* kGroups = R"([
  {"id":"g1","name":"Group1 · 정문 감시","sort":0,"members":["ptz1","b1","b5"]},
  {"id":"g2","name":"Group2 · 주차 관제","sort":1,"members":["b6","b7","d8"]},
  {"id":"g3","name":"야간 순찰","sort":2,"members":["b9","b5","ptz1","d8","d4","b6","b7","d1"]}
])";

// 진단: record 채널 — streaming = 녹화 중, 복도 DomeCam4 는 live 만 streaming(연결됐지만 녹화 안 됨), 후문 = backoff(끊김)
json diagnostics(const std::string& id) {
  std::string rec = "streaming", live = "idle";
  if (id == "d4") rec = "idle", live = "streaming";
  if (id == "b9") rec = "backoff";
  return {{"camera_id", id}, {"channels", {{"record", {{"state", rec}}}, {"live", {{"state", live}}}}}};
}

class CameraTreeFidelity : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(server.listen());
    rest.setBaseUrl(server.url());
    server.route("GET", "/api/v1/cameras", [](const FakeHttpServer::Request&) { return Response::json(200, json::parse(kCameras)); });
    server.route("GET", "/api/v1/regions", [](const FakeHttpServer::Request&) { return Response::json(200, json::parse(kRegions)); });
    server.route("GET", "/api/v1/groups", [](const FakeHttpServer::Request&) { return Response::json(200, json::parse(kGroups)); });
    server.route("GET", "/api/v1/cameras/", [](const FakeHttpServer::Request& req) {
      return Response::json(200, diagnostics(req.path.section(QLatin1Char('/'), -2, -2).toStdString()));
    }, true);
    // 확인 안 된 심각 이벤트 = 로비 DomeCam1(캔버스의 ⚑)
    server.route("GET", "/api/v1/events", [](const FakeHttpServer::Request&) {
      return Response::json(200, {{"events", json::array({{{"id", "e1"}, {"camera_id", "d1"}, {"severity", 3}}})}});
    });
  }
  void TearDown() override { ui::ThemeManager::instance().setTheme(ui::Theme::Dark); }

  static QString status(const CameraTree& t, const char* key) {
    QWidget* w = t.rowWidget(t.rowOf(QLatin1String(key)));
    return w ? w->property("status").toString() : QString();
  }
  void save(QWidget* w, const QString& name) {
    const QString dir = qEnvironmentVariable("NVR_GRAB_DIR");
    if (dir.isEmpty()) return;
    QDir().mkpath(dir);
    QApplication::processEvents();
    ASSERT_TRUE(w->grab().save(dir + QLatin1Char('/') + name));
  }

  FakeHttpServer server;
  net::RestClient rest;
};

}  // namespace

TEST_F(CameraTreeFidelity, MainBoardScenes) {
  for (ui::Theme theme : {ui::Theme::Dark, ui::Theme::Light}) {
    ui::ThemeManager::instance().setTheme(theme);
    const QString th = ui::themeId(theme);
    ui::MainWindow window;
    actions::ActionRegistry registry;
    actions::registerDefaults(registry);
    screens::ScreenHost host(&window, &registry);
    screens::ScreenContext ctx;
    ctx.rest = &rest;
    ctx.actions = &registry;
    ctx.window = &window;
    ctx.host = &host;
    screens::installCameraTree(ctx);
    auto* dock = window.findChild<QDockWidget*>(QStringLiteral("cameraTree"), Qt::FindDirectChildrenOnly);
    ASSERT_TRUE(dock);
    auto* tree = qobject_cast<CameraTree*>(dock->widget());
    ASSERT_TRUE(tree);
    tree->setRefreshInterval(0);
    window.resize(1440, 900);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window, kWait));
    ASSERT_TRUE(waitUntil([&] { return tree->body()->state() == ui::kit::ScreenState::State::Ready && !tree->busy(); }, kWait));
    ASSERT_TRUE(waitUntil([&] { return status(*tree, "d1") == QLatin1String("alarm") && status(*tree, "b9") == QLatin1String("offline"); },
                          kWait));
    // 캔버스처럼 102호 · 별관동 · 주차장은 접고 정문 PTZ-01 을 고른다
    for (const char* k : {"r:r102", "r:annex", "r:parking"}) tree->setExpanded(QLatin1String(k), false);
    tree->selectRow(tree->rowOf(QStringLiteral("ptz1")));
    EXPECT_EQ(status(*tree, "d4"), QStringLiteral("online"));  // 연결됐지만 녹화 안 됨
    EXPECT_EQ(status(*tree, "ptz1"), QStringLiteral("recording"));
    save(&window, QStringLiteral("main-region-%1.png").arg(th));

    tree->findChild<QPushButton*>(QStringLiteral("S1-08-mode-group"))->click();
    tree->setExpanded(QStringLiteral("g:g3"), false);
    save(&window, QStringLiteral("main-group-%1.png").arg(th));
    tree->findChild<QPushButton*>(QStringLiteral("S1-08-mode-all"))->click();
    save(&window, QStringLiteral("main-all-%1.png").arg(th));
    tree->findChild<QPushButton*>(QStringLiteral("S1-08-mode-region"))->click();

    tree->setSwitching(true);
    save(&window, QStringLiteral("main-switching-%1.png").arg(th));
    tree->setSwitching(false);
    tree->reload();  // 전환이 끝나면 호출자(설치)가 다시 읽는다
    ASSERT_TRUE(waitUntil([&] { return status(*tree, "d1") == QLatin1String("alarm") && status(*tree, "b9") == QLatin1String("offline"); },
                          kWait));

    // 조작 잠금 덮개(S1-18 — 잠금 모듈이 띄우는 것과 같은 이름)가 뜨면 흐리게
    auto* cover = new QWidget(host.overlayParent());
    cover->setObjectName(QStringLiteral("S1-18"));
    cover->show();
    ASSERT_TRUE(waitUntil([&] { return tree->controlLocked(); }, kWait));
    save(&window, QStringLiteral("main-lock-%1.png").arg(th));
    delete cover;
    EXPECT_FALSE(tree->controlLocked());
  }
}
