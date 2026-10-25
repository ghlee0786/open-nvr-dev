// 스트림 진단(S7) · 시스템 상태(S18) 화면 시험 — 가짜 REST 로 요소 ID · 6지표 · 시도 기록 거름 · 라이브 채널 닫힘 · 권한 없음 ·
// 지연(열린 타일 있음 / 없음) · 상태 카드 · 녹화 무결성 칸 클릭 → 재생 의도 · 서버 응답 없음 띠 · 설치(의도 · 작업 공간 · 별도 창)를 본다.
#include <QAbstractButton>
#include <QComboBox>
#include <QLabel>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/health/diagnostics_page.h"
#include "screens/health/health_page.h"
#include "screens/health/health_widgets.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/badge.h"
#include "ui/kit/data_table.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"
#include "video/live_pipeline.h"

using namespace nvr::client;
using namespace nvr::client::screens::health;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));

json stage(const char* name, qint64 t, bool ok = true, bool skipped = false, const char* detail = "") {
  return {{"stage", name}, {"t_ms", t}, {"ok", ok}, {"skipped", skipped}, {"detail", detail}};
}

json diagnostics(const char* live_state = "idle") {
  const json ok = {{"attempt", 1},
                   {"started_us", 1'761'200'000'000'000LL},
                   {"ok", true},
                   {"stages", json::array({stage("RESOLVE", 1), stage("TCP_CONNECT", 4), stage("OPTIONS", 16),
                                           stage("FIRST_KEYFRAME", 700), stage("STREAMING", 700),
                                           stage("FAILED", 9000, false, false, "RTP 5초 무수신")})}};
  const json failed = {{"attempt", 2},
                       {"started_us", 1'761'200'010'000'000LL},
                       {"ok", false},
                       {"stages", json::array({stage("TCP_CONNECT", 2000, false), stage("FAILED", 2000, false, false, "연결 거부")})}};
  const json fast = {{"attempt", 3},
                     {"started_us", 1'761'200'020'000'000LL},
                     {"ok", true},
                     {"stages", json::array({stage("TCP_CONNECT", 3), stage("OPTIONS", 3, true, true), stage("FIRST_KEYFRAME", 400),
                                             stage("STREAMING", 400)})}};
  return {{"camera_id", "a"},
          {"channels",
           {{"record",
             {{"state", "streaming"},
              {"attempts", json::array({ok, failed, fast})},
              {"stats", {{"bitrate_kbps", 4100.0}, {"fps", 20.0}, {"lost", 0}, {"jitter_ms", 0.4}, {"clock_skew_ms", 2400}}}}},
            {"live", {{"state", live_state}, {"attempts", json::array()}, {"stats", {{"bitrate_kbps", 0}, {"fps", 0}}}}}}}};
}

class HealthScreensTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "a"}, {"name", "정문"}}, {{"id", "b"}, {"name", "로비"}},
                                              {{"id", "c"}, {"name", "후문"}}}));
    });
    http_.route("GET", "/api/v1/cameras/a/diagnostics", [this](const auto&) {
      if (forbid_) return Response::error(403, QStringLiteral("forbidden"), QStringLiteral("권한 없음"));
      return Response::json(200, diagnostics());
    });
    http_.route("GET", "/api/v1/cameras/b/diagnostics",
                [](const auto&) { return Response::json(200, diagnostics("streaming")); });
    rest_.setBaseUrl(http_.url());
  }

  std::unique_ptr<DiagnosticsPage> diagPage(std::vector<LiveTap>* taps = nullptr) {
    DiagnosticsPage::Deps d;
    d.rest = &rest_;
    d.zone = kSeoul;
    d.lives = [taps](const QString&) { return taps ? *taps : std::vector<LiveTap>{}; };
    auto page = std::make_unique<DiagnosticsPage>(d);
    page->resize(1440, 860);
    page->refreshCameras();
    return page;
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    return root->findChild<T*>(name);
  }

  static QString value(QWidget* root, const QString& card) {
    return find<StatCard>(root, card)->value();
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  bool forbid_ = false;
};

}  // namespace

TEST_F(HealthScreensTest, DiagnosticsShowsStatsAndAttempts) {
  auto page = diagPage();
  auto* state = find<ui::kit::ScreenState>(page.get(), QStringLiteral("S7-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::Ready; }));
  EXPECT_EQ(page->objectName(), QStringLiteral("S7"));
  EXPECT_EQ(page->camera(), QStringLiteral("a"));
  EXPECT_EQ(find<QComboBox>(page.get(), QStringLiteral("S7-01-camera"))->count(), 3);
  EXPECT_EQ(value(page.get(), QStringLiteral("S7-02-state")), QStringLiteral("✓ STREAMING"));
  EXPECT_EQ(find<StatCard>(page.get(), QStringLiteral("S7-02-state"))->tone(), Tone::Ok);
  EXPECT_EQ(value(page.get(), QStringLiteral("S7-02-bitrate")), QStringLiteral("4.1 Mbps"));
  EXPECT_EQ(value(page.get(), QStringLiteral("S7-02-skew")), QStringLiteral("▲ +2.4초"));
  EXPECT_EQ(find<StatCard>(page.get(), QStringLiteral("S7-02-skew"))->tone(), Tone::Warn);
  EXPECT_EQ(find<StatCard>(page.get(), QStringLiteral("S7-02-queue"))->tone(), Tone::Muted);
  EXPECT_EQ(find<ui::kit::ScreenState>(page.get(), QStringLiteral("S7-04-state"))->state(), SState::ServerPending);
  // 일반 경로의 마지막 시도 = 실패한 #2(TCP_CONNECT 에서 2초)
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-03-full-total"))->text(), QStringLiteral("2000 ms"));
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-03-fast-total"))->text(), QStringLiteral("400 ms"));

  // 시도 기록 — 새 시도가 위
  auto* table = find<ui::kit::DataTable>(page.get(), QStringLiteral("S7-05"));
  auto* model = qobject_cast<QStandardItemModel*>(table->model());
  ASSERT_EQ(model->rowCount(), 3);
  EXPECT_EQ(model->item(0, 0)->text(), QStringLiteral("3"));
  EXPECT_EQ(model->item(1, 3)->text(), QStringLiteral("✕ 실패"));
  EXPECT_EQ(model->item(2, 3)->text(), QStringLiteral("▲ 끊김"));
  EXPECT_EQ(model->item(2, 6)->text(), QStringLiteral("700 ms"));
  EXPECT_FALSE(find<QLabel>(page.get(), QStringLiteral("S7-05-drop"))->isHidden());
  find<QAbstractButton>(page.get(), QStringLiteral("S7-05-bad"))->click();
  EXPECT_EQ(model->rowCount(), 2);

  // 끊김 → 녹화 무결성 보기 = system.health
  QSignalSpy spy(page.get(), &DiagnosticsPage::intentRequested);
  find<QAbstractButton>(page.get(), QStringLiteral("S7-05-integrity"))->click();
  ASSERT_EQ(spy.count(), 1);
  EXPECT_EQ(spy[0][0].toString(), QStringLiteral("system.health"));

  // 라이브 채널이 닫혀 있으면 안내
  find<QAbstractButton>(page.get(), QStringLiteral("S7-01-live"))->click();
  EXPECT_EQ(page->channel(), DiagnosticsPage::Channel::Live);
  auto* stack = find<QWidget>(page.get(), QStringLiteral("S7-01-closed"))->parentWidget();
  EXPECT_EQ(qobject_cast<QStackedWidget*>(stack)->currentWidget()->objectName(), QStringLiteral("S7-01-closed"));
  EXPECT_FALSE(find<QWidget>(page.get(), QStringLiteral("S7-01-test"))->isEnabled());

  // 다른 카메라(camera.diagnose 가 부르는 길)
  page->setCamera(QStringLiteral("b"));
  ASSERT_TRUE(waitFor([&] { return value(page.get(), QStringLiteral("S7-02-state")) == QStringLiteral("✓ STREAMING") &&
                                   page->camera() == QStringLiteral("b"); }));
  EXPECT_EQ(qobject_cast<QStackedWidget*>(stack)->currentWidget()->objectName(), QStringLiteral("S7-conn"));
}

TEST_F(HealthScreensTest, DiagnosticsNoPermission) {
  forbid_ = true;
  auto page = diagPage();
  auto* state = find<ui::kit::ScreenState>(page.get(), QStringLiteral("S7-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::NoPermission; }));
}

TEST_F(HealthScreensTest, DiagnosticsLatencyReadsOpenTile) {
  std::vector<LiveTap> taps;
  auto page = diagPage(&taps);
  ASSERT_TRUE(waitFor([&] { return page->camera() == QStringLiteral("a"); }));
  find<QAbstractButton>(page.get(), QStringLiteral("S7-tab-lat"))->click();
  EXPECT_EQ(page->view(), DiagnosticsPage::View::Latency);
  auto* lat = find<ui::kit::ScreenState>(page.get(), QStringLiteral("S7-06-state"));
  EXPECT_EQ(lat->state(), SState::Empty);
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-06-samples"))->text(), QStringLiteral("측정 프레임 0"));

  video::LivePipeline pipeline;
  taps.push_back({QStringLiteral("a"), &pipeline});
  page->refreshLatency();
  EXPECT_EQ(lat->state(), SState::Ready);
  auto* model = qobject_cast<QStandardItemModel*>(find<ui::kit::DataTable>(page.get(), QStringLiteral("S7-06"))->model());
  ASSERT_EQ(model->rowCount(), 7);
  EXPECT_TRUE(model->item(5, 0)->text().startsWith(QStringLiteral("PC 합계")));
  EXPECT_EQ(model->item(5, 1)->text(), QStringLiteral("—"));  // 아직 표시한 프레임이 없다
  EXPECT_EQ(find<ui::kit::ScreenState>(page.get(), QStringLiteral("S7-06-hist-state"))->state(), SState::Empty);
}

TEST_F(HealthScreensTest, HealthCardsIntegrityAndOffline) {
  constexpr qint64 kH = 3'600'000'000LL;
  const qint64 now = QDateTime(QDate(2026, 10, 23), QTime(15, 30), kSeoul).toMSecsSinceEpoch() * 1000;
  const qint64 from = QDateTime(QDate(2026, 10, 22), QTime(16, 0), kSeoul).toMSecsSinceEpoch() * 1000;
  http_.route("GET", "/api/v1/system/health", [](const auto&) {
    return Response::json(200, {{"kcrypto_state", "APPROVED"}, {"cameras", 3}, {"recording", 2}, {"role", "active"}, {"epoch", 4}});
  });
  http_.route("GET", "/api/v1/recordings/timeline", [=](const auto&) {
    return Response::json(
        200, {{"cameras", json::array({{{"id", "a"}, {"spans", json::array({json::array({from, now, 1})})}},
                                       {{"id", "b"},
                                        {"spans", json::array({json::array({from, from + 5 * kH, 1}),
                                                               json::array({from + 6 * kH, now, 1})})}},
                                       {{"id", "c"}, {"spans", json::array()}}})}});
  });
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.now = [now] { return now; };
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  HealthPage page(d);
  page.resize(1440, 900);
  EXPECT_EQ(page.objectName(), QStringLiteral("S18"));
  page.reload();
  auto* cards = find<ui::kit::ScreenState>(&page, QStringLiteral("S18-02-state"));
  auto* integrity = find<ui::kit::ScreenState>(&page, QStringLiteral("S18-01-state"));
  ASSERT_TRUE(waitFor([&] { return cards->state() == SState::Ready && integrity->state() == SState::Ready; }));
  ASSERT_TRUE(waitFor([&] { return value(&page, QStringLiteral("S18-02-recording")).contains(QStringLiteral("2 / 3")) &&
                                   find<StatCard>(&page, QStringLiteral("S18-02-recording"))->detail().contains(QStringLiteral("공백 1대")); }));
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-recording")), QStringLiteral("✕ 2 / 3"));
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-recording"))->tone(), Tone::Bad);
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-crypto")), QStringLiteral("✓ APPROVED"));
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-cluster")), QStringLiteral("✓ Active"));
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-storage"))->tone(), Tone::Muted);  // 볼륨 값이 응답에 없다
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-license"))->tone(), Tone::Muted);
  EXPECT_EQ(find<ui::kit::ScreenState>(&page, QStringLiteral("S18-04-state"))->state(), SState::ServerPending);
  EXPECT_EQ(find<ui::kit::ScreenState>(&page, QStringLiteral("S18-03-state"))->state(), SState::ServerPending);
  EXPECT_TRUE(find<QWidget>(&page, QStringLiteral("S18-07"))->isHidden());
  EXPECT_EQ(find<QLabel>(&page, QStringLiteral("S18-06-decoder"))->text(), QStringLiteral("열린 라이브 없음"));
  // 녹화 2/3 + 공백 카메라 1대
  EXPECT_EQ(page.issueCount(), 2);
  EXPECT_EQ(find<ui::kit::Badge>(&page, QStringLiteral("S18-issues"))->text(), QStringLiteral("문제 2건"));
  const auto reqs = http_.requests("GET", QStringLiteral("/api/v1/recordings/timeline"));
  ASSERT_FALSE(reqs.isEmpty());
  EXPECT_EQ(reqs.back().query.queryItemValue(QStringLiteral("cameras")), QStringLiteral("a,b,c"));
  EXPECT_EQ(reqs.back().query.queryItemValue(QStringLiteral("from")).toLongLong(), from);

  // 문제 카메라 b 가 첫 줄 — 5번째 칸(21:00)을 누르면 그 시각 재생
  QSignalSpy spy(&page, &HealthPage::intentRequested);
  auto* grid = find<QWidget>(&page, QStringLiteral("S18-01"));
  page.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&page));
  spy.clear();
  QTest::mouseClick(grid, Qt::LeftButton, {}, QPoint(130 + int((grid->width() - 130 - 64 - 8) / 24.0 * 5.5), 20 + 11));
  ASSERT_GE(spy.count(), 1);
  EXPECT_EQ(spy.back()[0].toString(), QStringLiteral("playback.open"));
  const QVariantMap args = spy.back()[1].toMap();
  EXPECT_EQ(args.value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("b")});
  EXPECT_EQ(args.value(QStringLiteral("at_us")).toLongLong(), from + 5 * kH);
  EXPECT_TRUE(find<QAbstractButton>(&page, QStringLiteral("S18-01-diagnose"))->text().startsWith(QStringLiteral("로비")));

  // 서버 응답 없음 — 값은 그대로, 띠
  http_.close();
  page.reloadHealth();
  ASSERT_TRUE(waitFor([&] { return page.offline(); }));
  EXPECT_FALSE(find<QWidget>(&page, QStringLiteral("S18-offline"))->isHidden());
  EXPECT_TRUE(find<QLabel>(&page, QStringLiteral("S18-offline-text"))->text().startsWith(QStringLiteral("▲ 서버 응답 없음")));
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-crypto")), QStringLiteral("✓ APPROVED"));
  EXPECT_EQ(cards->state(), SState::Ready);
  page.hide();
}

TEST(HealthInstall, RegistersWorkspaceToolWindowAndIntents) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installHealth(ctx);
  EXPECT_TRUE(host.hasIntent(QStringLiteral("camera.diagnose")));
  EXPECT_TRUE(host.hasIntent(QStringLiteral("system.health")));
  auto* page = window.findChild<DiagnosticsPage*>(QStringLiteral("S7"));
  ASSERT_NE(page, nullptr);

  host.invoke(QStringLiteral("camera.diagnose"), {{QStringLiteral("camera"), QStringLiteral("cam9")}});
  EXPECT_EQ(window.workspace(), Workspace::Diagnostics);

  EXPECT_EQ(window.toolWindow(QStringLiteral("health")), nullptr);  // 처음 열 때 만든다
  host.invoke(QStringLiteral("system.health"));
  QWidget* tool = window.toolWindow(QStringLiteral("health"));
  ASSERT_NE(tool, nullptr);
  EXPECT_NE(tool->findChild<HealthPage*>(QStringLiteral("S18")), nullptr);
  EXPECT_TRUE(host.menuActions(QStringLiteral("창")).isEmpty());  // 메뉴 단언 때문에 미룬 자리(결정 기록)
  tool->close();
}
