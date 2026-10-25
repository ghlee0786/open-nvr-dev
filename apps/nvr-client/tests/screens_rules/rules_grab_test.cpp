// 이벤트 규칙(S19) 와이어프레임 대조용 화면 — 캔버스(EventRules.dc.html)의 처음 상태와 같은 가짜 데이터(규칙 6개 · 최근 7일 알람)로
// 1440×900 주 창의 설정 › 이벤트 규칙 페이지를 띄운다. NVR_TEST_GRAB_DIR=<폴더> 면 상태마다 PNG 를 남긴다
// (scripts/e2e-compare.ps1 -Board EventRules -Client <png> 로 나란히 비교). 폴더가 없어도 같은 화면을 띄워 모양의 계약을 단언한다.
#include <QApplication>
#include <QDateTime>
#include <QDialog>
#include <QPainter>
#include <QLabel>
#include <QPushButton>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "screens/installers.h"
#include "screens/rules/rules_page.h"
#include "screens/rules/symbol_label.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::rules;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
using Response = FakeHttpServer::Response;

namespace {

constexpr int kWait = 15000;

// 캔버스 renderVals 의 규칙 6개와 같은 내용(서버 계약 모양)
json canvasRules() {
  auto days = json::array({1, 2, 3, 4, 5, 6, 7});
  return json::array({
      {{"id", "r1"},
       {"name", "야간 주차장 침입"},
       {"enabled", true},
       {"priority", 3},
       {"triggers", {{{"type", "camera.intrusion"}}, {{"type", "camera.line"}}}},
       {"conditions",
        {{"cameras", {{"all", false}, {"regions", {"rp"}}}},
         {"schedule", {{"days", days}, {"from", "22:00"}, {"to", "06:00"}}},
         {"object", "person"},
         {"min_duration_s", 3},
         {"suppress_s", 60},
         {"armed", "야간 경계"}}},
       {"actions",
        {{{"type", "alarm"}},
         {{"type", "record"}, {"pre_s", 5}, {"post_s", 30}},
         {{"type", "preset"}, {"camera", "ptz"}, {"preset", "2"}},
         {{"type", "relay"}, {"camera", "ptz"}, {"output", "1"}, {"seconds", 10}},
         {{"type", "layout"}},
         {{"type", "webhook"}, {"url", "https://hub.example/nvr"}},
         {{"type", "notify"}, {"to", "당직자"}}}}},
      {{"id", "r2"},
       {"name", "비상벨"},
       {"enabled", true},
       {"priority", 2},
       {"triggers", {{{"type", "camera.io"}}}},
       {"conditions", {{"cameras", {{"all", false}, {"cameras", {"b1"}}}}, {"suppress_s", 10}}},
       {"actions",
        {{{"type", "alarm"}}, {{"type", "preset"}, {"camera", "ptz"}, {"preset", "3"}}, {{"type", "record"}, {"pre_s", 10}, {"post_s", 60}}}}},
      {{"id", "r3"},
       {"name", "카메라 가림 · 각도 변경"},
       {"enabled", true},
       {"priority", 2},
       {"triggers", {{{"type", "camera.tamper"}}}},
       {"conditions", {{"cameras", {{"all", true}}}, {"min_duration_s", 5}}},
       {"actions", {{{"type", "alarm"}}, {{"type", "notify"}, {"to", "facility@"}}}}},
      {{"id", "r4"},
       {"name", "녹화 공백 30초"},
       {"enabled", true},
       {"priority", 3},
       {"triggers", {{{"type", "recording.integrity"}}, {{"type", "camera.offline"}}}},
       {"conditions", {{"cameras", {{"all", true}}}, {"min_duration_s", 30}}},
       {"actions", {{{"type", "alarm"}}, {{"type", "notify"}, {"to", "당직자 SMS"}}}}},
      {{"id", "r5"},
       {"name", "관리자 로그인 실패 3회"},
       {"enabled", true},
       {"priority", 3},
       {"triggers", {{{"type", "auth.login_failed"}}}},
       {"conditions", {{"cameras", {{"all", true}}}}},
       {"actions", {{{"type", "notify"}, {"to", "security@"}}}}},
      {{"id", "r6"},
       {"name", "주말 로비 모션"},
       {"enabled", false},
       {"priority", 1},
       {"triggers", {{{"type", "camera.motion"}}}},
       {"conditions",
        {{"cameras", {{"all", false}, {"cameras", {"l1", "l2"}}}},
         {"schedule", {{"days", {6, 7}}, {"from", "00:00"}, {"to", "00:00"}}}}},
       {"actions", {{{"type", "record"}, {"pre_s", 5}, {"post_s", 10}}}}},
  });
}

// 카메라 48대 — 주차장 14대(주차 BulletCam7 포함) · 본관 34대
json canvasCameras() {
  json cams = json::array();
  for (int i = 1; i <= 14; ++i)
    cams.push_back({{"id", "p" + std::to_string(i)}, {"name", "주차 BulletCam" + std::to_string(i)}, {"region_id", "rp"}});
  cams.push_back({{"id", "ptz"}, {"name", "정문 PTZ-01"}, {"region_id", "rm"}});
  cams.push_back({{"id", "b1"}, {"name", "BulletCam1"}, {"region_id", "rm"}});
  cams.push_back({{"id", "l1"}, {"name", "로비 DomeCam1"}, {"region_id", "rm"}});
  cams.push_back({{"id", "l2"}, {"name", "로비 DomeCam2"}, {"region_id", "rm"}});
  for (int i = static_cast<int>(cams.size()) + 1; i <= 48; ++i)
    cams.push_back({{"id", "c" + std::to_string(i)}, {"name", "본관 DomeCam" + std::to_string(i)}, {"region_id", "rm"}});
  return cams;
}

// 최근 7일 알람 — r1: 알람 74건(묶음 합 212) · 오경보 31, r2: 6건 · 오경보 1, r3: 3, r4: 4건(묶음 합 9), r5: 1
json canvasAlarms(qint64 now_us) {
  json list = json::array();
  int n = 0;
  auto add = [&](const char* rule, int count, const char* state) {
    list.push_back({{"id", "a" + std::to_string(++n)}, {"rule_id", rule}, {"count", count}, {"state", state},
                    {"severity", "critical"}, {"opened_us", now_us - qint64(n) * 60'000'000}});
  };
  for (int i = 0; i < 74; ++i) add("r1", i < 64 ? 3 : 2, i < 31 ? "false_alarm" : "resolved");  // 64×3 + 10×2 = 212
  for (int i = 0; i < 6; ++i) add("r2", 1, i == 0 ? "false_alarm" : "resolved");
  for (int i = 0; i < 3; ++i) add("r3", 1, "resolved");
  for (int i = 0; i < 4; ++i) add("r4", i == 0 ? 3 : 2, "resolved");  // 3 + 2×3 = 9
  add("r5", 1, "resolved");
  return list;
}

class RulesGrabTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    const qint64 now = QDateTime::currentMSecsSinceEpoch() * 1000;
    http_.route("GET", "/api/v1/event-rules", [](const auto&) { return Response::json(200, canvasRules()); });
    http_.route("GET", "/api/v1/regions", [](const auto&) {
      return Response::json(200, json::array({{{"id", "rm"}, {"parent_id", ""}, {"name", "본관"}},
                                              {{"id", "rp"}, {"parent_id", "rm"}, {"name", "주차장"}}}));
    });
    http_.route("GET", "/api/v1/groups", [](const auto&) { return Response::json(200, json::array()); });
    http_.route("GET", "/api/v1/cameras", [](const auto&) { return Response::json(200, canvasCameras()); });
    http_.route("GET", "/api/v1/alarms", [now](const auto&) { return Response::json(200, canvasAlarms(now)); });
    http_.route("GET", "/api/v1/events", [now](const auto&) {
      return Response::json(200, {{"events", json::array({{{"id", "e1"}, {"type", "camera.intrusion"}, {"camera_id", "p7"},
                                                           {"start_us", now - 120'000'000}}})}});
    });
    rest_.setBaseUrl(http_.url());
    window.resize(1440, 900);
    window.appBar()->setCrumb(QStringLiteral("관제센터 A"));
    window.appBar()->setUser(QStringLiteral("admin"));
  }

  RulesPage* open() {
    screens::installRules({nullptr, &rest_, nullptr, nullptr, &registry, &window, nullptr, nullptr, &host});
    window.show();
    EXPECT_TRUE(QTest::qWaitForWindowExposed(&window));
    host.invoke(QStringLiteral("rules.open"), {{QStringLiteral("rule_id"), QStringLiteral("r1")}});
    auto* p = qobject_cast<RulesPage*>(window.settingsPage(QStringLiteral("rules")));
    EXPECT_NE(p, nullptr);
    if (p) EXPECT_TRUE(waitUntil([p] { return p->hasDraft() && p->draft().id == QStringLiteral("r1"); }, kWait));
    return p;
  }

  void grab(const QString& name, QWidget* extra = nullptr) {
    const QString dir = qEnvironmentVariable("NVR_TEST_GRAB_DIR");
    for (int i = 0; i < 4; ++i) QApplication::processEvents();  // 겹친 레이아웃 요청(안쪽 → 바깥)을 모두 처리
    if (dir.isEmpty()) return;
    QImage img = window.grab().toImage();
    if (extra) {
      // 대화 상자는 따로 뜨는 창이다 — 주 창 그림 가운데에 겹쳐 그린다(캔버스는 같은 판 위에 그린다)
      QPainter p(&img);
      const QImage d = extra->grab().toImage();
      p.drawImage((img.width() - d.width()) / 2, (img.height() - d.height()) / 2, d);
    }
    img.save(dir + QStringLiteral("/") + name);
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
};

}  // namespace

TEST_F(RulesGrabTest, CanvasStartTestAndDelete) {
  RulesPage* p = open();
  ASSERT_NE(p, nullptr);
  EXPECT_EQ(p->rules().size(), 6);
  grab(QStringLiteral("s19-start.png"));

  QTest::mouseClick(p->findChild<QPushButton*>(QStringLiteral("S19-05-run")), Qt::LeftButton);
  auto* panel = p->findChild<QWidget*>(QStringLiteral("S19-05"));
  ASSERT_TRUE(waitUntil([&] { return panel->property("testState").toString() == QStringLiteral("done"); }, kWait));
  grab(QStringLiteral("s19-test.png"));
  // 캔버스 모양의 계약 — 무장 조건이 있으면 ▲ 통과(무장 조건 제외), 통계 오경보 31(42%) ▲ · 전후 비교
  auto* verdict = p->findChild<SymbolLabel*>(QStringLiteral("S19-05-verdict"));
  ASSERT_NE(verdict, nullptr);
  EXPECT_EQ(verdict->text(), QStringLiteral("통과(무장 조건 제외)"));
  EXPECT_EQ(p->findChild<SymbolLabel*>(QStringLiteral("S19-06-false"))->text(), QStringLiteral("오경보 31 (42%)"));
  EXPECT_EQ(p->findChild<QLabel*>(QStringLiteral("S19-06-fired"))->text(), QStringLiteral("212"));
  EXPECT_EQ(p->findChild<QLabel*>(QStringLiteral("S19-03-scope-text"))->text(), QStringLiteral("주차장 (하위 포함 14대)"));

  p->modeReal();
  grab(QStringLiteral("s19-realask.png"));
  p->modeMock();

  QDialog* dlg = p->askDelete();
  ASSERT_NE(dlg, nullptr);
  ASSERT_TRUE(waitUntil([&] { return dlg->isVisible(); }, kWait));
  grab(QStringLiteral("s19-delete.png"), dlg);
  dlg->reject();

  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  grab(QStringLiteral("s19-test-light.png"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}
