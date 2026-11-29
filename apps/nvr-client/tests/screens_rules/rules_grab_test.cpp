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

// 캔버스 renderVals 의 규칙 6개와 같은 내용(서버 계약 모양). r1 의 마지막 저장은 오늘 14:20(캔버스 '저장됨 14:20').
json canvasRules() {
  auto days = json::array({1, 2, 3, 4, 5, 6, 7});
  const qint64 saved_us = QDateTime(QDate::currentDate(), QTime(14, 20)).toMSecsSinceEpoch() * 1000;
  return json::array({
      {{"id", "r1"},
       {"name", "야간 주차장 침입"},
       {"enabled", true},
       {"priority", 3},
       {"updated_us", saved_us},
       {"sop", json::array({"경광등 · 현장 영상 확인"})},
       {"triggers", {{{"type", "camera.intrusion"}}, {{"type", "camera.line"}, {"direction", "a_to_b"}}}},
       {"conditions",
        {{"cameras", {{"all", false}, {"regions", {"rp"}}}},
         {"schedule", {{"days", days}, {"from", "22:00"}, {"to", "06:00"}, {"holidays", true}}},
         {"object", "person"},
         {"min_duration_s", 3},
         {"suppress_s", 60},
         {"armed", "야간 경계"}}},
       {"actions",
        {{{"type", "alarm"}},
         {{"type", "record"}, {"pre_s", 5}, {"post_s", 30}},
         {{"type", "preset"}, {"camera", "ptz"}, {"preset", "2"}, {"home_s", 30}},
         {{"type", "relay"}, {"camera", "ptz"}, {"output", "1"}, {"output_name", "경광등"}, {"seconds", 10}},
         {{"type", "layout"}},
         {{"type", "webhook"}, {"url", "https://hub.example/nvr"}, {"name", "통합관제"}, {"retries", 3}},
         {{"type", "notify"}, {"channel", "mail_sms"}, {"to", "당직자"}, {"delay_min", 5}}}}},
      {{"id", "r2"},
       {"name", "비상벨"},
       {"enabled", true},
       {"priority", 2},
       {"triggers", {{{"type", "camera.io"}, {"input", "1"}}}},
       {"conditions", {{"cameras", {{"all", false}, {"cameras", {"b1"}}}}, {"suppress_s", 10}}},
       {"actions",
        {{{"type", "alarm"}},
         {{"type", "preset"}, {"camera", "ptz"}, {"preset", "3"}, {"preset_name", "경비실"}, {"home_s", 0}},
         {{"type", "record"}, {"pre_s", 10}, {"post_s", 60}}}}},
      {{"id", "r3"},
       {"name", "카메라 가림 · 각도 변경"},
       {"enabled", true},
       {"priority", 2},
       {"triggers", {{{"type", "camera.tamper"}}}},
       {"conditions", {{"cameras", {{"all", true}}}, {"min_duration_s", 5}}},
       {"actions", {{{"type", "alarm"}}, {{"type", "notify"}, {"channel", "mail"}, {"to", "시설팀"}, {"address", "facility@"}}}}},
      {{"id", "r4"},
       {"name", "녹화 공백 30초"},
       {"enabled", true},
       {"priority", 3},
       {"triggers", {{{"type", "recording.integrity"}}, {{"type", "camera.offline"}}}},
       {"conditions", {{"cameras", {{"all", true}}}, {"min_duration_s", 30}}},
       {"actions", {{{"type", "alarm"}}, {{"type", "notify"}, {"channel", "sms"}, {"to", "당직자"}}}}},
      {{"id", "r5"},
       {"name", "관리자 로그인 실패 3회"},
       {"enabled", true},
       {"priority", 3},
       {"triggers", {{{"type", "auth.login_failed"}}}},
       {"conditions", {{"cameras", {{"all", true}}}}},
       {"actions", {{{"type", "audit"}}, {{"type", "notify"}, {"channel", "mail"}, {"to", "보안관리자"}, {"address", "security@"}}}}},
      {{"id", "r6"},
       {"name", "주말 로비 모션"},
       {"enabled", false},
       {"priority", 1},
       {"triggers", {{{"type", "camera.motion"}}}},
       {"conditions",
        {{"cameras", {{"all", false}, {"cameras", {"l1", "l2"}}}},
         {"schedule", {{"days", {6, 7}}, {"from", "00:00"}, {"to", "00:00"}}}}},
       {"actions", {{{"type", "record"}, {"pre_s", 5}, {"post_s", 10}, {"clip", false}}}}},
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
    // 캔버스 가상 이벤트 '주차 BulletCam7 · 침입 · 사람 · 4초 · 23:10' — 어제 23:10 의 최근 이벤트
    const qint64 at = QDateTime(QDate::currentDate().addDays(-1), QTime(23, 10)).toMSecsSinceEpoch() * 1000;
    http_.route("GET", "/api/v1/events", [at](const auto&) {
      return Response::json(200, {{"events", json::array({{{"id", "e1"}, {"type", "camera.intrusion"}, {"camera_id", "p7"},
                                                           {"data", {{"object", "person"}}}, {"start_us", at}, {"end_us", at + 4'000'000}}})}});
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

  void grab(const QString& name) {
    const QString dir = qEnvironmentVariable("NVR_TEST_GRAB_DIR");
    for (int i = 0; i < 4; ++i) QApplication::processEvents();  // 겹친 레이아웃 요청(안쪽 → 바깥)을 모두 처리
    if (dir.isEmpty()) return;
    // 삭제 확인 창은 주 창 안의 자식 판이라 주 창 그림에 함께 찍힌다(캔버스와 같은 판)
    window.grab().toImage().save(dir + QStringLiteral("/") + name);
  }

  // 편집 칸 스크롤 안에서 그 위젯이 위아래로 잘리지 않고 다 보이나
  static bool fullyVisible(QWidget* w) {
    QWidget* viewport = w->parentWidget();
    while (viewport && viewport->objectName() != QStringLiteral("qt_scrollarea_viewport")) viewport = viewport->parentWidget();
    if (!viewport) return false;
    const QRect r(w->mapTo(viewport, QPoint(0, 0)), w->size());
    return viewport->rect().contains(r);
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
  EXPECT_EQ(p->findChild<QLabel*>(QStringLiteral("S19-03-schedule-text"))->text(), QStringLiteral("매일 22:00 ~ 06:00 · 공휴일 종일"));
  EXPECT_EQ(p->findChild<QLabel*>(QStringLiteral("S19-02-label-1"))->text(), QStringLiteral("라인 통과 — 방향 A→B"));
  EXPECT_EQ(p->findChild<QLabel*>(QStringLiteral("S19-05-event"))->text(), QStringLiteral("주차 BulletCam7 · 침입 · 사람 · 4초 · 23:10"));
  EXPECT_EQ(p->findChild<SymbolLabel*>(QStringLiteral("S19-status"))->text(), QStringLiteral("저장됨 14:20"));
  // 시험 패널을 열어도 S19-06 통계 줄은 다 보인다(캔버스 1440×900)
  EXPECT_TRUE(fullyVisible(p->findChild<QWidget*>(QStringLiteral("S19-06"))));

  QTest::mouseClick(p->findChild<QPushButton*>(QStringLiteral("S19-05-real")), Qt::LeftButton);
  grab(QStringLiteral("s19-realask.png"));
  QTest::mouseClick(p->findChild<QPushButton*>(QStringLiteral("S19-05-realCancel")), Qt::LeftButton);

  QTest::mouseClick(p->findChild<QPushButton*>(QStringLiteral("S19-06-delete")), Qt::LeftButton);
  auto* dlg = window.findChild<QDialog*>(QStringLiteral("S19-06-dialog"));
  ASSERT_NE(dlg, nullptr);
  ASSERT_TRUE(waitUntil([&] { return dlg->isVisible(); }, kWait));
  grab(QStringLiteral("s19-delete.png"));
  QTest::mouseClick(dlg->findChild<QPushButton*>(QStringLiteral("S19-06-cancel")), Qt::LeftButton);

  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  grab(QStringLiteral("s19-test-light.png"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}
