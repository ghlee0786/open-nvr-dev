// 이중화(S14) 화면 시험 — 가짜 REST 로 노드 · 복제 지연 · 증인 · 녹화 배치 · 전환 이력 · 서버 준비 중 표시 · 단일 노드 · 1초 갱신 ·
// 수동 전환(위험 확인 · 방식 · 사유 · 대상 이름) · 전환 실패 · 전환 중/독립 운영 띠 · 권한 없음(비활성 + 툴팁 · 403 카드) · 서버 전환 중 잠김 ·
// 설치(설정 페이지 storage · cluster)를 본다. 기다림은 모두 조건 대기다.
#include <QDateTime>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "screens/storage_cluster/cluster_page.h"
#include "screens/storage_cluster/storage_page.h"
#include "session_fixture.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::storage_cluster;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

constexpr int kWait = 15000;

qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }

class ClusterPageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    status_ = {{"node", "A"},
               {"name", "NODE-A"},
               {"role", "active"},
               {"epoch", 7},
               {"oplog_seq", 120},
               {"url", "https://nvr-a.site.local:7443"},
               {"witness", "10.0.0.1:443"},
               {"witness_reach", {{"NODE-A", true}, {"NODE-B", true}}},
               {"cameras", 48},
               {"live_relay", 19},
               {"lease_remaining_ms", 4200},
               {"replication", {{"lag_seq", 0}}},
               {"placement", {{"failover", 42}, {"dual", 6}, {"edge_backfill", 29}, {"session_over", 0}}},
               {"history", json::array({{{"at_us", 1'760'000'000'000'000}, {"kind", "failover"}, {"from", "A"}, {"to", "B"}, {"epoch", 6},
                                         {"detect_ms", 6100}, {"resume_ms", 2300}, {"gap_cameras", 42}, {"gap_avg_ms", 8900}, {"cause", "NODE-A 전원 장애"}},
                                        {{"at_us", 1'760'100'000'000'000}, {"kind", "switchover"}, {"mode", "overlap"}, {"from", "B"}, {"to", "A"},
                                         {"epoch", 7}, {"cause", "복구 후 되돌림"}}})},
               {"peers", json::array({{{"node", "B"}, {"name", "NODE-B"}, {"role", "standby"}, {"epoch", 7}, {"oplog_seq", 120},
                                       {"url", "https://nvr-b.site.local:7443"}, {"last_ok_us", nowUs()}, {"heartbeat_rtt_ms", 0.4}, {"can_promote", true}}})}};
    http_.route("GET", "/api/v1/cluster/status", [this](const auto&) {
      if (status_code_ != 200) return Response::error(status_code_, QStringLiteral("forbidden"), QStringLiteral("x"));
      json s = status_;
      if (s.contains("peers") && !s["peers"].empty()) s["peers"][0]["last_ok_us"] = nowUs();
      return Response::json(200, s);
    });
    http_.route("POST", "/api/v1/cluster/switchover", [this](const auto&) {
      if (switch_code_ != 200) return Response::error(switch_code_, QStringLiteral("conflict"), QStringLiteral("승격을 받아 준 피어가 없다"));
      status_["role"] = "standby";
      status_["peers"][0]["role"] = "active";
      return Response::json(200, status_);
    });
    rest_.setBaseUrl(http_.url());
  }

  std::unique_ptr<ClusterPage> page(net::SessionManager* session = nullptr) {
    auto p = std::make_unique<ClusterPage>(ClusterPage::Deps{session ? session->rest() : &rest_, session});
    p->resize(1440, 900);
    p->show();
    EXPECT_TRUE(waitUntil([&] { return state(p.get())->state() == SState::Ready; }, kWait));
    return p;
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static ui::kit::ScreenState* state(QWidget* root) { return find<ui::kit::ScreenState>(root, QStringLiteral("S14-state")); }
  static QString text(QWidget* root, const QString& name) { return find<QLabel>(root, name)->text(); }

  FakeHttpServer http_;
  net::RestClient rest_;
  json status_;
  int status_code_ = 200, switch_code_ = 200;
};

}  // namespace

TEST_F(ClusterPageTest, ShowsNodesReplicationWitnessPlacementAndHistory) {
  auto p = page();
  EXPECT_EQ(p->objectName(), QStringLiteral("S14"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-epoch")), QStringLiteral("epoch 7"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-role-0")), QStringLiteral("● ACTIVE"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-name-0")), QStringLiteral("NODE-A · 이 노드"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-role-1")), QStringLiteral("○ STANDBY"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S14-01-role-1"))->property("role").toString(), QStringLiteral("standby"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-01-detail-0")).contains(QStringLiteral("녹화 48대 · 라이브 중계 19")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-01-detail-0")).contains(QStringLiteral("임대 4.2초 남음")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-01-detail-1")).contains(QStringLiteral("하트비트 왕복 0.4 ms")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-01-detail-1")).contains(QStringLiteral("승격 ✓ 가능")));
  EXPECT_EQ(p->findChild<QLabel*>(QStringLiteral("S14-01-single")), nullptr);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S14-03"))->property("lagState").toString(), QStringLiteral("ok"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-03")).startsWith(QStringLiteral("oplog seq NODE-A 120 · NODE-B 120 · 지연 0건")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-02-text")).contains(QStringLiteral("✓ NODE-A 도달 · ✓ NODE-B 도달")));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-02-pending"))->isVisible());
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-04-text")).contains(QStringLiteral("이중 녹화 6대")));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-04-pending"))->isVisible());
  // 이력: 최근 것이 위
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-05-kind-0")), QStringLiteral("수동 · 겹쳐 넘기기 B→A"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-05-gap-0")), QStringLiteral("✓ 0초"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-05-gap-1")), QStringLiteral("▲ 42대 · 평균 8.9초"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-05-pending"))->isVisible());
  EXPECT_FALSE(find<QLabel>(p.get(), QStringLiteral("S14-05-empty"))->isVisible());
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-07"))->isVisible());
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
  EXPECT_EQ(p->switchTarget(), QStringLiteral("NODE-B"));
}

TEST_F(ClusterPageTest, PollsEverySecondWhileVisible) {
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return http_.requests("GET", QStringLiteral("/api/v1/cluster/status")).size() >= 3; }, kWait));
  p->hide();
  const auto seen = http_.requests("GET", QStringLiteral("/api/v1/cluster/status")).size();
  // 숨기면 멈춘다 — 다음 주기 둘이 지날 만큼 이벤트 루프를 돌려도(조건이 맞으면 안 되므로 상한까지 돈다) 늘지 않는다
  EXPECT_FALSE(waitUntil([&] { return http_.requests("GET", QStringLiteral("/api/v1/cluster/status")).size() > seen + 1; }, 2 * ClusterPage::kPollMs + 500));
}

TEST_F(ClusterPageTest, CurrentServerShapeShowsPendingSectionsAndSingleNode) {
  // 지금 서버가 주는 모양 — history · placement · witness_reach · 노드 부하 필드가 없고 피어도 없다
  status_ = {{"node", "nvr-1"}, {"role", "active"}, {"epoch", 1}, {"oplog_seq", 5}, {"witness", ""}, {"replication", {{"lag_seq", 0}}},
             {"peers", json::array()}};
  auto p = page();
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S14-05-pending"))->isVisible());
  EXPECT_EQ(find<QWidget>(p.get(), QStringLiteral("S14-05-pending"))->property("screenState").toString(), QStringLiteral("server_pending"));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S14-04-pending"))->isVisible());
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-02-pending"))->isVisible());  // 증인 자체가 없다
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-02-text")).startsWith(QStringLiteral("증인 없음")));
  // 보이는 레이아웃에 더한 위젯은 다음 이벤트 루프에서 보인다(Qt 의 지연 show) — 조건 대기
  EXPECT_TRUE(waitUntil([&] { return find<QLabel>(p.get(), QStringLiteral("S14-01-single"))->isVisible(); }, kWait));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S14-03"))->property("lagState").toString(), QStringLiteral("single"));
  auto* sw = find<QPushButton>(p.get(), QStringLiteral("S14-06"));
  EXPECT_FALSE(sw->isEnabled());
  EXPECT_EQ(sw->toolTip(), QStringLiteral("넘겨받을 Standby 노드가 없습니다"));
  EXPECT_EQ(p->askSwitchover(), nullptr);
}

TEST_F(ClusterPageTest, StandbyLagOverTenSecondsWarns) {
  status_["role"] = "standby";
  status_["replication"] = {{"lag_seq", 12}, {"last_ok_us", nowUs() - 15'000'000}};
  status_["peers"][0]["role"] = "active";
  auto p = page();
  auto* repl = find<QLabel>(p.get(), QStringLiteral("S14-03"));
  EXPECT_EQ(repl->property("lagState").toString(), QStringLiteral("warn"));
  EXPECT_TRUE(repl->text().startsWith(QStringLiteral("▲ ")));
  EXPECT_TRUE(repl->text().contains(QStringLiteral("지연 12건")));
  // 이 노드가 Standby 면 수동 전환은 Active 에서 한다
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
}

TEST_F(ClusterPageTest, SwitchoverIsDangerousAndSendsModeReason) {
  auto p = page();
  auto* dlg = qobject_cast<ui::kit::DangerConfirm*>(p->askSwitchover());
  ASSERT_NE(dlg, nullptr);
  EXPECT_EQ(dlg->objectName(), QStringLiteral("S14-06-dialog"));
  EXPECT_TRUE(find<QLabel>(dlg, QStringLiteral("S14-06-estimate"))->text().contains(QStringLiteral("공백 0초")));
  find<QRadioButton>(dlg, QStringLiteral("S14-06-immediate"))->setChecked(true);
  EXPECT_TRUE(find<QLabel>(dlg, QStringLiteral("S14-06-estimate"))->text().contains(QStringLiteral("첫 I-frame")));
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->reasonEdit()->setText(QStringLiteral("NODE-A 펌웨어 점검"));
  dlg->nameEdit()->setText(QStringLiteral("NODE-A"));  // 넘겨받는 노드 이름이어야 한다
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->nameEdit()->setText(QStringLiteral("NODE-B"));
  EXPECT_TRUE(dlg->executeButton()->isEnabled());
  dlg->executeButton()->click();
  ASSERT_TRUE(waitUntil([&] { return !http_.requests("POST", QStringLiteral("/api/v1/cluster/switchover")).isEmpty(); }, kWait));
  const json body = http_.requests("POST", QStringLiteral("/api/v1/cluster/switchover")).front().json();
  EXPECT_EQ(body["mode"], "immediate");
  EXPECT_EQ(body["reason"], "NODE-A 펌웨어 점검");
  EXPECT_EQ(body["to"], "NODE-B");
  // 응답 = 새 상태(이 노드는 standby) — 요청 띠가 걷히고 버튼은 꺼진다
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S14-01-role-0")) == QStringLiteral("○ STANDBY"); }, kWait));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-07"))->isVisible());
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-msg")).startsWith(QStringLiteral("✓ 전환 요청됨 · NODE-B")));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
}

TEST_F(ClusterPageTest, SwitchoverFailureIsShown) {
  switch_code_ = 409;
  auto p = page();
  auto* dlg = qobject_cast<ui::kit::DangerConfirm*>(p->askSwitchover());
  ASSERT_NE(dlg, nullptr);
  dlg->reasonEdit()->setText(QStringLiteral("점검"));
  dlg->nameEdit()->setText(QStringLiteral("NODE-B"));
  dlg->executeButton()->click();
  // 보내는 동안은 요청 띠
  ASSERT_TRUE(waitUntil([&] { return find<QLabel>(p.get(), QStringLiteral("S14-msg"))->isVisible(); }, kWait));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-msg")), QStringLiteral("✕ 전환 실패 · 승격을 받아 준 피어가 없다"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-07"))->isVisible());
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
}

TEST_F(ClusterPageTest, ServerReportedSwitchingAndIndependentBanners) {
  status_["switching"] = {{"to", "NODE-B"}, {"rec_done", 31}, {"rec_total", 42}, {"relogin_done", 4}, {"relogin_total", 6}};
  auto p = page();
  auto* banner = find<QWidget>(p.get(), QStringLiteral("S14-07"));
  EXPECT_TRUE(banner->isVisible());
  EXPECT_EQ(banner->property("mode").toString(), QStringLiteral("switching"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-07-text")), QStringLiteral("↻ NODE-B 로 전환 중… 녹화 이전 31 / 42 · 클라이언트 재로그인 4 / 6"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
  status_.erase("switching");
  status_["independent"] = {{"since_us", nowUs() - 130'000'000}};
  ASSERT_TRUE(waitUntil([&] { return banner->property("mode").toString() == QStringLiteral("independent"); }, kWait));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-07-text")).startsWith(QStringLiteral("▲ 독립 운영 모드")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-07-text")).contains(QStringLiteral("✕ 설정 변경 막힘")));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
  status_.erase("independent");
  ASSERT_TRUE(waitUntil([&] { return !banner->isVisible(); }, kWait));
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
}

TEST_F(ClusterPageTest, ForbiddenStatusIsNoPermission) {
  status_code_ = 403;
  ClusterPage p({&rest_, nullptr});
  p.show();
  ASSERT_TRUE(waitUntil([&] { return state(&p)->state() == SState::NoPermission; }, kWait));
  EXPECT_FALSE(find<QPushButton>(&p, QStringLiteral("S14-06"))->isEnabled());
}

TEST_F(ClusterPageTest, WithoutClusterManageButtonIsDisabledWithTooltip) {
  net::SessionManager session;
  ASSERT_TRUE(test::loginSession(http_, session, {QStringLiteral("storage.manage")}));
  auto p = page(&session);  // 이 가짜 서버는 보기를 허락한다(보기 권한은 서버가 정한다)
  auto* sw = find<QPushButton>(p.get(), QStringLiteral("S14-06"));
  EXPECT_TRUE(sw->isVisible());
  EXPECT_FALSE(sw->isEnabled());
  EXPECT_EQ(sw->toolTip(), QStringLiteral("권한: cluster.manage 필요"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S14-ro"))->isVisible());
  EXPECT_EQ(p->askSwitchover(), nullptr);
  // 이 PC 연결: 노드 목록 · 평문(가짜 서버)
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-08-text")).contains(QStringLiteral("노드 목록 A")));
}

TEST_F(ClusterPageTest, ClientSwitchingLocksAndResumes) {
  net::SessionManager session;
  ASSERT_TRUE(test::loginSession(http_, session, {QStringLiteral("cluster.manage")}));
  auto p = page(&session);
  ASSERT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
  EXPECT_FALSE(find<QLabel>(p.get(), QStringLiteral("S14-ro"))->isVisible());
  ASSERT_TRUE(test::startSwitching(http_, session));
  auto* banner = find<QWidget>(p.get(), QStringLiteral("S14-07"));
  ASSERT_TRUE(waitUntil([&] { return banner->isVisible(); }, kWait));
  EXPECT_EQ(banner->property("mode").toString(), QStringLiteral("switching"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-07-text")).startsWith(QStringLiteral("↻ 다른 노드로 전환 중")));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->toolTip(), QStringLiteral("전환 중 · 조작 잠김"));
  ASSERT_TRUE(test::finishSwitching(http_, session));
  ASSERT_TRUE(waitUntil([&] { return !banner->isVisible() && find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled(); }, kWait));
}

TEST(StorageClusterInstall, RegistersSettingsPages) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installStorageCluster(ctx);
  EXPECT_TRUE(window.settingsPageIds().contains(QStringLiteral("storage")));
  EXPECT_TRUE(window.settingsPageIds().contains(QStringLiteral("cluster")));
  EXPECT_EQ(window.settingsPage(QStringLiteral("storage")), nullptr);  // 처음 열 때 만든다
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("storage")}});
  auto* storage = qobject_cast<StoragePage*>(window.settingsPage(QStringLiteral("storage")));
  ASSERT_NE(storage, nullptr);
  EXPECT_EQ(storage->objectName(), QStringLiteral("S13"));
  // 로그인 전(권한 없음) = 버튼은 보이되 꺼진다
  EXPECT_FALSE(storage->can(QStringLiteral("storage.manage")));
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("cluster")}});
  auto* cluster = qobject_cast<ClusterPage*>(window.settingsPage(QStringLiteral("cluster")));
  ASSERT_NE(cluster, nullptr);
  EXPECT_EQ(cluster->objectName(), QStringLiteral("S14"));
  EXPECT_FALSE(cluster->canManage());
}
