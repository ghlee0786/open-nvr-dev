// 카메라 트리(S1-08) 와이어프레임 대조용 화면 — Main.dc.html 왼쪽 트리와 같은 데이터(본관동 › 정문 · 101호 · 102호 ·
// 1층 로비 · 2층 복도 / 별관동 / 주차장 / 외곽 › 후문)를 가짜 서버(listen(0))로 띄워 1440×900 주 창에 꽂는다.
// NVR_GRAB_DIR 이 있으면 지역 · 그룹 · 전체 · 서버 전환 중 · 조작 잠금(실제 LockManager) · 일시 오류 장면을 PNG 로
// 남긴다(scripts/e2e-compare.ps1 로 캔버스와 나란히 본다). 그림이 없어도 장면마다 모양 단언은 늘 한다. 비동기는 조건 대기.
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
#include "screens/login/lock_manager.h"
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

  static QStringList labels(const CameraTree& t) {
    QStringList out;
    for (const Row& r : t.rows()) out << QString(r.depth, QLatin1Char(' ')) + r.label;
    return out;
  }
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
    const size_t region_rows = tree->rows().size();

    // 지역 장면 모양: 칩 수 = 끊김 1(후문) · 녹화 안 됨 1(복도) · 이벤트 1(로비 DomeCam1), 머리 개수 10/11
    auto chip = [&](const char* id) { return tree->findChild<QToolButton*>(QStringLiteral("S1-08-filter-") + QLatin1String(id)); };
    EXPECT_EQ(tree->findChild<QLabel*>(QStringLiteral("S1-08-count"))->text(), QStringLiteral("10/11"));
    EXPECT_EQ(chip("offline")->text(), QStringLiteral("끊김 1"));
    EXPECT_EQ(chip("not_recording")->text(), QStringLiteral("녹화 안 됨 1"));
    EXPECT_EQ(chip("event")->text(), QStringLiteral("이벤트 1"));
    EXPECT_EQ(tree->rows().front().label, QStringLiteral("본관동"));
    const QStringList region_labels = labels(*tree);
    EXPECT_TRUE(region_labels.contains(QStringLiteral("  102호")));
    EXPECT_FALSE(region_labels.contains(QStringLiteral("   DomeCam3")));  // 102호는 접힘

    // 그룹 장면: 캔버스 Group1 = 정문 PTZ-01 · BulletCam1 · 별관 BulletCam5(그룹 순서), Group2, 야간 순찰(접힘)
    tree->findChild<QPushButton*>(QStringLiteral("S1-08-mode-group"))->click();
    tree->setExpanded(QStringLiteral("g:g3"), false);
    EXPECT_EQ(tree->mode(), Mode::Group);
    EXPECT_EQ(labels(*tree), (QStringList{QStringLiteral("Group1 · 정문 감시"), QStringLiteral(" 정문 PTZ-01"),
                                          QStringLiteral(" BulletCam1"), QStringLiteral(" 별관 BulletCam5"),
                                          QStringLiteral("Group2 · 주차 관제"), QStringLiteral(" 주차 BulletCam6"),
                                          QStringLiteral(" 주차 BulletCam7"), QStringLiteral(" 지하 DomeCam8"),
                                          QStringLiteral("야간 순찰"), QStringLiteral("그룹 없음"), QStringLiteral(" DomeCam3"),
                                          QStringLiteral(" 로비 DomeCam2")}));
    save(&window, QStringLiteral("main-group-%1.png").arg(th));

    // 전체 장면: 폴더 없이 11대
    tree->findChild<QPushButton*>(QStringLiteral("S1-08-mode-all"))->click();
    EXPECT_EQ(tree->rows().size(), 11u);
    for (const Row& r : tree->rows()) EXPECT_FALSE(r.folder);
    save(&window, QStringLiteral("main-all-%1.png").arg(th));
    tree->findChild<QPushButton*>(QStringLiteral("S1-08-mode-region"))->click();

    // 서버 전환 중 장면: 띠 · 개수 –/11 · 칩 수 – (0 이 아니라 모름) · 상태 칩 꺼짐 · 점은 모름
    tree->setSwitching(true);
    ASSERT_TRUE(waitUntil([&] { return status(*tree, "ptz1") == QLatin1String("unknown"); }, kWait));
    EXPECT_TRUE(tree->findChild<QWidget*>(QStringLiteral("S1-08-switching"))->isVisible());
    EXPECT_EQ(tree->findChild<QLabel*>(QStringLiteral("S1-08-count"))->text(), QStringLiteral("–/11"));
    EXPECT_EQ(chip("offline")->text(), QStringLiteral("끊김 –"));
    EXPECT_EQ(chip("not_recording")->text(), QStringLiteral("녹화 안 됨 –"));
    EXPECT_EQ(chip("event")->text(), QStringLiteral("이벤트 –"));
    EXPECT_FALSE(chip("event")->isEnabled());
    save(&window, QStringLiteral("main-switching-%1.png").arg(th));
    tree->setSwitching(false);
    tree->reload();  // 전환이 끝나면 호출자(설치)가 다시 읽는다
    ASSERT_TRUE(waitUntil([&] { return status(*tree, "d1") == QLatin1String("alarm") && status(*tree, "b9") == QLatin1String("offline"); },
                          kWait));
    ASSERT_TRUE(waitUntil([&] { return !tree->busy(); }, kWait));
    tree->selectRow(tree->rowOf(QStringLiteral("ptz1")));

    // 조작 잠금 장면: 실제 잠금 모듈(S1-18 덮개 + 띠)이 뜨면 트리는 흐리고(0.45) 입력이 막힌다
    {
      screens::login::LockManager locks(ctx);
      locks.setIdleIntervalMs(0);
      locks.setControlLock(true);
      ASSERT_TRUE(waitUntil([&] { return tree->controlLocked(); }, kWait));
      EXPECT_TRUE(window.findChild<QWidget*>(QStringLiteral("S1-18-bar")));
      EXPECT_TRUE(tree->graphicsEffect());
      QTest::mouseClick(tree->rowWidget(tree->rowOf(QStringLiteral("b1"))), Qt::LeftButton);
      EXPECT_EQ(tree->selectedKeys(), QStringList{QStringLiteral("ptz1")});
      save(&window, QStringLiteral("main-lock-%1.png").arg(th));
    }
    ASSERT_TRUE(waitUntil([&] { return !tree->controlLocked(); }, kWait));

    // 일시 오류 장면: 한 번 받은 뒤 목록을 새로 받지 못하면 직전 값은 흐리게 · 띠에 원인 + [다시 시도]
    server.route("GET", "/api/v1/cameras", [](const FakeHttpServer::Request&) {
      return Response::error(503, QStringLiteral("unavailable"), QStringLiteral("잠시 안 됨"));
    });
    tree->reload();
    ASSERT_TRUE(waitUntil([&] { return !tree->busy() && tree->body()->state() == ui::kit::ScreenState::State::Error; }, kWait));
    EXPECT_EQ(tree->rows().size(), region_rows);
    EXPECT_FALSE(tree->rowWidget(0)->isEnabled());
    EXPECT_TRUE(tree->findChild<QWidget*>(QStringLiteral("stateBanner"))->isVisible());
    save(&window, QStringLiteral("main-error-%1.png").arg(th));
    server.route("GET", "/api/v1/cameras", [](const FakeHttpServer::Request&) { return Response::json(200, json::parse(kCameras)); });
  }
}
