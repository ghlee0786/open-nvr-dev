// 이중화(S14) 화면 시험 — 가짜 REST 로 노드 상자 · 하트비트 · 설정 복제 · 증인 · 보관 노드 · 녹화 배치 · 전환 이력 · 서버 준비 중 표시 ·
// 단일 노드 · 1초 갱신 · 와이어프레임 Cluster.dc.html 의 핸들러(openDlg · closeDlg ×2 · modeOverlap · modeNow · toggleAck · startRun) ·
// 전환 실패 · 전환 중/독립 운영 띠 · 권한 없음(비활성 + 툴팁 + 보기 전용 칩 · 403 카드) · 서버 전환 중 잠김 · 설치를 본다.
// 기다림은 모두 조건 대기다.
#include <QCheckBox>
#include <QDateTime>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QToolButton>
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
               {"oplog_seq", 18422},
               {"url", "https://nvr-a.site.local:7443"},
               {"witness", "10.0.0.1:443"},
               {"witness_name", "코어 스위치"},
               {"witness_reach", {{"NODE-A", true}, {"NODE-B", true}}},
               {"cameras", 48},
               {"live_relay", 19},
               {"cpu_pct", 23},
               {"rx_mbps", 312},
               {"write_mbs", 39},
               {"lease_remaining_ms", 4200},
               {"lease_ms", 5000},
               {"clients", 6},
               {"replication", {{"lag_seq", 0}, {"lag_ms", 200}}},
               {"placement", {{"failover", 42}, {"dual", 6}, {"dual_names", "정문 · 금고 · 서버실"}, {"edge_backfill", 29}, {"session_over", 0},
                              {"session_limited", 3}, {"gop_long", 9}}},
               {"archive", {{"name", "archive-01"}, {"url", "10.0.0.30"}, {"queued", 37}}},
               {"history", json::array({{{"at_us", 1'760'000'000'000'000}, {"kind", "failover"}, {"from", "A"}, {"to", "B"}, {"epoch", 6},
                                         {"detect_ms", 6100}, {"resume_ms", 2300}, {"gap_cameras", 42}, {"gap_avg_ms", 8900}, {"cause", "NODE-A 전원 장애"}},
                                        {{"at_us", 1'760'100'000'000'000}, {"kind", "switchover"}, {"mode", "overlap"}, {"from", "B"}, {"to", "A"},
                                         {"epoch", 7}, {"overlap_ms", 30000}, {"cause", "복구 후 되돌림"}}})},
               {"peers", json::array({{{"node", "B"}, {"name", "NODE-B"}, {"role", "standby"}, {"epoch", 7}, {"oplog_seq", 18422},
                                       {"url", "https://nvr-b.site.local:7443"}, {"last_ok_us", nowUs()}, {"heartbeat_rtt_ms", 0.4},
                                       {"heartbeat_failures", 0}, {"cameras_dual", 6}, {"cameras_standby", 42}, {"cpu_pct", 6}, {"rx_mbps", 41},
                                       {"can_promote", true}}})}};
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
    // 유지보수 모드 — 서버 계약 추가 필요(기본은 아직 없는 서버: 404)
    http_.route("POST", "/api/v1/cluster/maintenance", [this](const FakeHttpServer::Request& r) {
      if (maint_code_ != 200) return Response::error(maint_code_, QStringLiteral("not_found"), QStringLiteral("x"));
      const json b = r.json();
      if (b.value("enable", false)) status_["maintenance"] = {{"node", b.value("node", "")}, {"since_us", nowUs()}};
      else status_.erase("maintenance");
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
  static T* find(QObject* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static ui::kit::ScreenState* state(QWidget* root) { return find<ui::kit::ScreenState>(root, QStringLiteral("S14-state")); }
  static QString text(QObject* root, const QString& name) { return find<QLabel>(root, name)->text(); }
  static bool shown(QObject* root, const QString& name) {
    auto* w = root->findChild<QWidget*>(name);
    return w && w->isVisible();
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  json status_;
  int status_code_ = 200, switch_code_ = 200, maint_code_ = 404;
};

}  // namespace

TEST_F(ClusterPageTest, ShowsNodesLikeWireframe) {
  auto p = page();
  EXPECT_EQ(p->objectName(), QStringLiteral("S14"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-epoch")), QStringLiteral("epoch 7 · 임대 5초 · 갱신 1초"));
  // A 상자(Active) · B 상자(Standby)
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-name-0")), QStringLiteral("NODE-A"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-role-0")), QStringLiteral("● ACTIVE"));
  EXPECT_EQ(find<QWidget>(p.get(), QStringLiteral("S14-01-node-0"))->property("node").toString(), QStringLiteral("active"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-role-1")), QStringLiteral("○ STANDBY"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S14-01-role-1"))->property("role").toString(), QStringLiteral("standby"));
  EXPECT_EQ(find<QWidget>(p.get(), QStringLiteral("S14-01-node-1"))->property("node").toString(), QStringLiteral("standby"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-mgmt-0")), QStringLiteral("✓ 정상"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-rec-0")), QStringLiteral("✓ 48대 · 라이브 중계 19"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-load-0")), QStringLiteral("CPU 23% · 수신 312 Mbps · 쓰기 39 MB/s"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-lease-0")), QStringLiteral("4.2초 남음 · 갱신 중"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-mgmt-1")), QStringLiteral("대기 · 읽기 전용"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-rec-1")), QStringLiteral("✓ 이중 녹화 6 · 대기 42"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-promote-1")), QStringLiteral("✓ 가능"));
  EXPECT_EQ(p->findChild<QLabel*>(QStringLiteral("S14-01-single")), nullptr);
  // 가운데: 하트비트 · 설정 복제
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-03-rtt")), QStringLiteral("왕복 0.4 ms · 실패 0"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S14-03"))->property("lagState").toString(), QStringLiteral("ok"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-03")), QStringLiteral("seq 18,422 / 18,422 · 0.2초"));
  // 증인 점선 줄 · 보관 노드
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-02-addr")), QStringLiteral("10.0.0.1:443"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-02-name")), QStringLiteral("코어 스위치"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-02-text")), QStringLiteral("✓ NODE-A 도달 · ✓ NODE-B 도달"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-02-pending"))->isVisible());
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-01-archive-state")), QStringLiteral("▲ 업로드 대기 37"));
  // 녹화 배치 · 이 PC 연결
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-04-failover")), QStringLiteral("42대"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-04-dual")), QStringLiteral("6대"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-04-dual-names")), QStringLiteral("정문 · 금고 · 서버실"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-04-edge")), QStringLiteral("29대"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-04-over")), QStringLiteral("✓ 0"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-04-pending"))->isVisible());
  // 이력: 최근 것이 위 · 겹침 시간
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-05-kind-0")), QStringLiteral("수동 · 겹쳐 넘기기 B→A"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-05-detect-0")), QStringLiteral("겹침 30초"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-05-gap-0")), QStringLiteral("✓ 0초"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-05-detect-1")), QStringLiteral("6.1초 + 2.3초"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-05-gap-1")), QStringLiteral("▲ 42대 · 평균 8.9초"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-05-pending"))->isVisible());
  EXPECT_FALSE(find<QLabel>(p.get(), QStringLiteral("S14-05-empty"))->isVisible());
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-07"))->isVisible());
  // 머리줄 버튼: 수동 전환 · 유지보수 모드 모두 켜짐(와이어프레임 정상 상태)
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
  auto* maint = find<QPushButton>(p.get(), QStringLiteral("S14-06-maint"));
  EXPECT_TRUE(maint->isVisible());
  EXPECT_TRUE(maint->isEnabled());
  EXPECT_EQ(maint->text(), QStringLiteral("유지보수 모드"));
  EXPECT_EQ(maint->toolTip(), QStringLiteral("Standby 를 점검용으로 빼고 자동 장애 조치를 멈춥니다"));
  EXPECT_FALSE(find<QLabel>(p.get(), QStringLiteral("S14-ro"))->isVisible());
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
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-04-failover")), QStringLiteral("—"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-02-pending"))->isVisible());  // 증인 자체가 없다
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-02-addr")).startsWith(QStringLiteral("증인 없음")));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-01-archive"))->isVisible());
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-epoch")), QStringLiteral("epoch 1"));
  // 보이는 레이아웃에 더한 위젯은 다음 이벤트 루프에서 보인다(Qt 의 지연 show) — 조건 대기
  EXPECT_TRUE(waitUntil([&] { return shown(p.get(), QStringLiteral("S14-01-single")); }, kWait));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-03-box"))->isVisible());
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
  // 이 노드가 Standby 면 수동 전환은 Active 에서 한다
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
}

TEST_F(ClusterPageTest, SwitchoverDialogHandlers) {
  // openDlg · modeOverlap · modeNow · toggleAck · closeDlg(✕ · 취소) · startRun
  auto p = page();
  find<QPushButton>(p.get(), QStringLiteral("S14-06"))->click();
  QPointer<QDialog> dlg = p->findChild<QDialog*>(QStringLiteral("S14-06-dialog"));
  ASSERT_TRUE(dlg);
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-dialog-title")), QStringLiteral("수동 전환 NODE-A → NODE-B"));
  EXPECT_EQ(dlg->property("mode").toString(), QStringLiteral("overlap"));
  EXPECT_TRUE(find<QToolButton>(dlg, QStringLiteral("S14-06-overlap"))->isChecked());
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-1-kind")), QStringLiteral("장애 조치 · 겹침 가능"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-1-count")), QStringLiteral("39대"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-2-gap")), QStringLiteral("▲ 1.5~2.5초"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-note")), QStringLiteral("소요 약 40초 · 클라이언트 6대 자동 재로그인 · 라이브 끊김 약 1초"));
  auto* ack = find<QCheckBox>(dlg, QStringLiteral("S14-06-ack"));
  EXPECT_EQ(ack->text(), QStringLiteral("3대에 최대 2.5초 공백이 생기는 것을 확인했습니다"));
  auto* start = find<QPushButton>(dlg, QStringLiteral("S14-06-start"));
  EXPECT_FALSE(start->isEnabled());
  EXPECT_EQ(start->toolTip(), QStringLiteral("공백 확인에 체크해야 합니다"));
  ack->click();  // toggleAck
  EXPECT_TRUE(ack->isChecked());
  EXPECT_FALSE(start->isEnabled());  // 사유(필수)도 있어야 한다
  EXPECT_EQ(start->toolTip(), QStringLiteral("사유를 입력해야 합니다"));
  find<QLineEdit>(dlg, QStringLiteral("S14-06-reason"))->setText(QStringLiteral("NODE-A 디스크 3 교체 작업"));
  EXPECT_TRUE(start->isEnabled());
  // 사유 라벨은 와이어프레임대로 "사유 (필수)" 한 번(필수 표시 * 를 겹쳐 달지 않는다) · 접근 이름에 필수
  EXPECT_EQ(text(dlg, QStringLiteral("formLabel")), QStringLiteral("사유 (필수)"));
  EXPECT_EQ(find<QLineEdit>(dlg, QStringLiteral("S14-06-reason"))->accessibleName(), QStringLiteral("사유 필수"));
  // modeNow — 표 · 안내 · 확인 글이 바뀐다. 확인 체크는 그대로(와이어프레임: ack 유지)
  find<QToolButton>(dlg, QStringLiteral("S14-06-immediate"))->click();
  EXPECT_EQ(dlg->property("mode").toString(), QStringLiteral("immediate"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-0-kind")), QStringLiteral("이중 녹화"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-1-kind")), QStringLiteral("장애 조치"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-1-count")), QStringLiteral("42대"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-1-gap")), QStringLiteral("▲ 1.5~2.5초"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-2-kind")), QStringLiteral("GOP 2초 카메라"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-2-count")), QStringLiteral("9대"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-2-gap")), QStringLiteral("▲ 최대 3초"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-note")), QStringLiteral("소요 약 3초 · 클라이언트 6대 자동 재로그인 · 라이브 끊김 약 1초"));
  EXPECT_EQ(ack->text(), QStringLiteral("42대에 최대 3초 공백이 생기는 것을 확인했습니다"));
  EXPECT_TRUE(ack->isChecked());
  EXPECT_TRUE(start->isEnabled());
  // 이미 고른 방식을 다시 눌러도 바뀌는 것이 없다
  find<QToolButton>(dlg, QStringLiteral("S14-06-immediate"))->click();
  EXPECT_TRUE(ack->isChecked());
  // modeOverlap 으로 되돌림 — 표 · 안내 · 확인 글이 겹쳐 넘기기 값으로 돌아온다
  find<QToolButton>(dlg, QStringLiteral("S14-06-overlap"))->click();
  EXPECT_EQ(dlg->property("mode").toString(), QStringLiteral("overlap"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-1-kind")), QStringLiteral("장애 조치 · 겹침 가능"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-1-count")), QStringLiteral("39대"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-1-gap")), QStringLiteral("✓ 0초"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-2-kind")), QStringLiteral("세션 한도로 즉시 이전"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-row-2-count")), QStringLiteral("3대"));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-note")), QStringLiteral("소요 약 40초 · 클라이언트 6대 자동 재로그인 · 라이브 끊김 약 1초"));
  EXPECT_EQ(ack->text(), QStringLiteral("3대에 최대 2.5초 공백이 생기는 것을 확인했습니다"));
  EXPECT_TRUE(ack->isChecked());
  // ✕ 닫기 — 아무것도 보내지 않는다
  find<QToolButton>(dlg, QStringLiteral("S14-06-dialog-close"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg.isNull(); }, kWait));
  // 취소 닫기
  QPointer<QDialog> d2 = p->askSwitchover();
  ASSERT_TRUE(d2);
  find<QPushButton>(d2, QStringLiteral("S14-06-cancel"))->click();
  ASSERT_TRUE(waitUntil([&] { return d2.isNull(); }, kWait));
  EXPECT_TRUE(http_.requests("POST", QStringLiteral("/api/v1/cluster/switchover")).isEmpty());
  // startRun — 즉시 넘기기 · 사유 · 대상
  QPointer<QDialog> d3 = p->askSwitchover();
  find<QToolButton>(d3, QStringLiteral("S14-06-immediate"))->click();
  find<QLineEdit>(d3, QStringLiteral("S14-06-reason"))->setText(QStringLiteral("NODE-A 펌웨어 점검"));
  find<QCheckBox>(d3, QStringLiteral("S14-06-ack"))->click();
  find<QPushButton>(d3, QStringLiteral("S14-06-start"))->click();
  ASSERT_TRUE(waitUntil([&] { return d3.isNull(); }, kWait));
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

TEST_F(ClusterPageTest, StartRunShowsSwitchingBannerUntilAnswer) {
  // startRun 직후(응답 전) — 전환 중 띠 · epoch 7 → 8
  switch_code_ = 409;
  auto p = page();
  QPointer<QDialog> dlg = p->askSwitchover();
  ASSERT_TRUE(dlg);
  find<QLineEdit>(dlg, QStringLiteral("S14-06-reason"))->setText(QStringLiteral("점검"));
  find<QCheckBox>(dlg, QStringLiteral("S14-06-ack"))->click();
  find<QPushButton>(dlg, QStringLiteral("S14-06-start"))->click();
  EXPECT_TRUE(p->requested());
  auto* banner = find<QWidget>(p.get(), QStringLiteral("S14-07"));
  EXPECT_EQ(banner->property("mode").toString(), QStringLiteral("switching"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-07-text")), QStringLiteral("↻ NODE-B 로 전환 중…"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-epoch")), QStringLiteral("epoch 7 → 8"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
  // 실패 응답 — 띠가 걷히고 다시 시도할 수 있다
  ASSERT_TRUE(waitUntil([&] { return shown(p.get(), QStringLiteral("S14-msg")); }, kWait));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-msg")), QStringLiteral("✕ 전환 실패 · 승격을 받아 준 피어가 없다"));
  EXPECT_FALSE(banner->isVisible());
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-epoch")), QStringLiteral("epoch 7 · 임대 5초 · 갱신 1초"));
  // 저장 실패 — 창은 그대로(사유 · 방식 · 확인 유지) · 창 안에도 원인 · [전환 시작] 다시 누름
  ASSERT_TRUE(dlg);
  EXPECT_TRUE(dlg->isVisible());
  EXPECT_TRUE(shown(dlg, QStringLiteral("S14-06-error")));
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-error")), QStringLiteral("✕ 전환 실패 · 승격을 받아 준 피어가 없다"));
  EXPECT_EQ(find<QLineEdit>(dlg, QStringLiteral("S14-06-reason"))->text(), QStringLiteral("점검"));
  EXPECT_TRUE(find<QCheckBox>(dlg, QStringLiteral("S14-06-ack"))->isChecked());
  auto* start = find<QPushButton>(dlg, QStringLiteral("S14-06-start"));
  EXPECT_TRUE(start->isEnabled());
  switch_code_ = 200;
  start->click();
  ASSERT_TRUE(waitUntil([&] { return dlg.isNull(); }, kWait));
  EXPECT_EQ(http_.requests("POST", QStringLiteral("/api/v1/cluster/switchover")).size(), 2);
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S14-msg")).startsWith(QStringLiteral("✓ 전환 요청됨")); }, kWait));
}

TEST_F(ClusterPageTest, MaintenanceModeDialogPendingThenOnAndOff) {
  auto p = page();
  auto* maint = find<QPushButton>(p.get(), QStringLiteral("S14-06-maint"));
  ASSERT_TRUE(maint->isEnabled());
  maint->click();
  QPointer<QDialog> dlg = p->findChild<QDialog*>(QStringLiteral("S14-06-maint-dialog"));
  ASSERT_TRUE(dlg);
  EXPECT_EQ(text(dlg, QStringLiteral("S14-06-maint-dialog-title")), QStringLiteral("유지보수 모드 · NODE-B"));
  EXPECT_TRUE(text(dlg, QStringLiteral("S14-06-maint-impact")).startsWith(QStringLiteral("▲ 자동 장애 조치 멈춤")));
  auto* ok = find<QPushButton>(dlg, QStringLiteral("S14-06-maint-ok"));
  EXPECT_FALSE(ok->isEnabled());  // 사유(필수)
  find<QLineEdit>(dlg, QStringLiteral("S14-06-maint-reason"))->setText(QStringLiteral("NODE-B 디스크 교체"));
  EXPECT_TRUE(ok->isEnabled());
  // 서버에 아직 없다(404) — 창 안에 서버 준비 중, 사유 유지
  ok->click();
  ASSERT_TRUE(waitUntil([&] { return dlg && shown(dlg, QStringLiteral("S14-06-maint-error")); }, kWait));
  EXPECT_TRUE(text(dlg, QStringLiteral("S14-06-maint-error")).startsWith(QStringLiteral("▲ 서버 준비 중")));
  EXPECT_TRUE(dlg->property("serverPending").toBool());
  EXPECT_EQ(find<QLineEdit>(dlg, QStringLiteral("S14-06-maint-reason"))->text(), QStringLiteral("NODE-B 디스크 교체"));
  // 서버가 받으면 닫히고 버튼이 "유지보수 끝내기"
  maint_code_ = 200;
  ok->click();
  ASSERT_TRUE(waitUntil([&] { return dlg.isNull(); }, kWait));
  const json body = http_.requests("POST", QStringLiteral("/api/v1/cluster/maintenance")).back().json();
  EXPECT_EQ(body["enable"], true);
  EXPECT_EQ(body["node"], "NODE-B");
  EXPECT_EQ(body["reason"], "NODE-B 디스크 교체");
  ASSERT_TRUE(waitUntil([&] { return maint->text() == QStringLiteral("유지보수 끝내기"); }, kWait));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-msg")).startsWith(QStringLiteral("✓ 유지보수 모드 · NODE-B")));
  // 끝내기
  QPointer<QDialog> off = p->askMaintenance();
  ASSERT_TRUE(off);
  EXPECT_EQ(text(off, QStringLiteral("S14-06-maint-dialog-title")), QStringLiteral("유지보수 끝내기 · NODE-B"));
  find<QLineEdit>(off, QStringLiteral("S14-06-maint-reason"))->setText(QStringLiteral("교체 끝"));
  find<QPushButton>(off, QStringLiteral("S14-06-maint-ok"))->click();
  ASSERT_TRUE(waitUntil([&] { return off.isNull(); }, kWait));
  EXPECT_EQ(http_.requests("POST", QStringLiteral("/api/v1/cluster/maintenance")).back().json()["enable"], false);
  ASSERT_TRUE(waitUntil([&] { return maint->text() == QStringLiteral("유지보수 모드"); }, kWait));
}

TEST_F(ClusterPageTest, ServerReportedSwitchingAndIndependentBanners) {
  status_["switching"] = {{"to", "NODE-B"}, {"rec_done", 31}, {"rec_total", 42}, {"relogin_done", 4}, {"relogin_total", 6}};
  auto p = page();
  auto* banner = find<QWidget>(p.get(), QStringLiteral("S14-07"));
  EXPECT_TRUE(banner->isVisible());
  EXPECT_EQ(banner->property("mode").toString(), QStringLiteral("switching"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-07-text")), QStringLiteral("↻ NODE-B 로 전환 중…"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-07-detail")), QStringLiteral("녹화 이전 31 / 42 · 클라이언트 재로그인 4 / 6"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S14-07-chips"))->isVisible());
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
  status_.erase("switching");
  status_["independent"] = {{"since_us", nowUs() - 130'000'000}};
  ASSERT_TRUE(waitUntil([&] { return banner->property("mode").toString() == QStringLiteral("independent"); }, kWait));
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-07-text")), QStringLiteral("▲ 독립 운영 모드"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-07-detail")).startsWith(QStringLiteral("관리 계층 응답 없음 2분")));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S14-07-chips"))->isVisible());
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-07-chip-3")), QStringLiteral("✕ 설정 변경 막힘"));
  EXPECT_EQ(find<QWidget>(p.get(), QStringLiteral("S14-01-node-0"))->property("node").toString(), QStringLiteral("indep"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-01-mgmt-0")).startsWith(QStringLiteral("✕ 응답 없음")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-03")).contains(QStringLiteral("복제 멈춤")));
  // 독립 운영: 두 버튼 모두 "관리 계층 복구 후 가능"
  for (const char* name : {"S14-06", "S14-06-maint"}) {
    auto* b = find<QPushButton>(p.get(), QString::fromLatin1(name));
    EXPECT_FALSE(b->isEnabled()) << name;
    EXPECT_EQ(b->toolTip(), QStringLiteral("관리 계층 복구 후 가능")) << name;
  }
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

// U-046 ui(t17v 헤드리스 분류 · 총괄 18:3x): 단일 노드 서버는 클러스터 라우트가 없어 GET /cluster/status 가 404 — 「서버 준비 중」 이
// 아니라 「단일 노드 — 이중화 꺼짐」(디자인 S14). 405 · 501 은 지금처럼 서버 준비 중.
TEST_F(ClusterPageTest, NotFoundStatusIsSingleNode) {
  status_code_ = 404;
  ClusterPage p({&rest_, nullptr});
  p.show();
  ASSERT_TRUE(waitUntil([&] { return state(&p)->state() == SState::Empty; }, kWait));
  EXPECT_EQ(state(&p)->findChild<QLabel*>(QStringLiteral("stateTitle"))->text(), QStringLiteral("단일 노드 — 이중화 꺼짐"));
  EXPECT_FALSE(find<QPushButton>(&p, QStringLiteral("S14-06"))->isEnabled());
}

TEST_F(ClusterPageTest, WithoutClusterManageIsReadOnly) {
  net::SessionManager session;
  ASSERT_TRUE(test::loginSession(http_, session, {QStringLiteral("storage.manage")}));
  auto p = page(&session);  // 이 가짜 서버는 보기를 허락한다(보기 권한은 서버가 정한다)
  for (const char* name : {"S14-06", "S14-06-maint"}) {
    auto* b = find<QPushButton>(p.get(), QString::fromLatin1(name));
    EXPECT_TRUE(b->isVisible()) << name;
    EXPECT_FALSE(b->isEnabled()) << name;
    EXPECT_EQ(b->toolTip(), QStringLiteral("권한: cluster.manage 필요")) << name;
  }
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S14-ro"))->isVisible());
  EXPECT_EQ(p->askSwitchover(), nullptr);
  // 이 PC 연결: 노드 목록 · TLS · 재개 자격
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-08-order")), QStringLiteral("A"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S14-08-node")).endsWith(QStringLiteral("· TLS")));
  // 재개 자격은 실제로 재개 비밀(resume_secret)을 가졌는지로(U-046 카드 2b — 옛: 연결만 보고 「✓ 유효 · 메모리에만」).
  // 남은 시간은 서버가 session.absolute_until_us 를 주기 전까지 —
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-08-resume")), QStringLiteral("✓ 유효 · 남은 —"));
}

// U-046 카드 2b: 재개가 거절되면(401 reauth_required) 「재인증 필요」 · 재개 비밀이 없으면 「없음」
TEST_F(ClusterPageTest, ResumeStateShowsReauthNeeded) {
  net::SessionManager session;
  ASSERT_TRUE(test::loginSession(http_, session, {QStringLiteral("cluster.manage")}));
  auto p = page(&session);
  http_.route("POST", QStringLiteral("/api/v1/auth/resume"), [](const auto&) {
    return Response::json(401, {{"error", {{"code", "reauth_required"}, {"message", "끝난 세션"}}}});
  });
  session.reportConnectionLost(QStringLiteral("시험"));
  ASSERT_TRUE(waitUntil([&] { return session.sessionEnded(); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S14-08-resume")) == QStringLiteral("✕ 재인증 필요"); }, kWait))
      << text(p.get(), QStringLiteral("S14-08-resume")).toStdString();
}

// U-046 ui S14-08 남은 시간(카드 2b 이어서): 로그인 · 재개 응답 session.absolute_until_us(µs, 재개로 늘지 않음, 0 = 옛 서버) —
// 「✓ 유효 · 남은 n시간 m분」(한 시간 밑이면 m분), 지났으면 만료. 0 · 없으면 「✓ 유효 · 남은 —」(옛 서버 그대로).
TEST_F(ClusterPageTest, ResumeShowsRemainingUntilAbsoluteExpiry) {
  qint64 until_us = 0;
  const auto answer = [&](const FakeHttpServer::Request&) {
    return Response::json(200, {{"token", "tok"},
                                {"resume_secret", "sec"},
                                {"user", {{"id", "u1"}, {"username", "admin"}}},
                                {"permissions", json::array({"cluster.manage"})},
                                {"session", {{"kind", "office"}, {"idle_s", 900}, {"lock_mode", "screen"}, {"absolute_until_us", until_us}}},
                                {"cluster", {{"nodes", json::array({{{"id", "A"}, {"url", http_.url().toString().toStdString()}, {"role", "active"}}})}}}});
  };
  http_.route("POST", QStringLiteral("/api/v1/auth/login"), answer);
  http_.route("GET", QStringLiteral("/api/v1/events/stream"), [](const auto&) { return Response::sseStream(); });
  net::SessionManager session;
  const auto signIn = [&](qint64 until) {
    until_us = until;
    session.login({http_.url().toString()}, QStringLiteral("admin"), QStringLiteral("pw"));
    return waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, kWait);
  };
  const qint64 now_us = QDateTime::currentMSecsSinceEpoch() * 1000;
  ASSERT_TRUE(signIn(now_us + (3 * 3600 + 12 * 60 + 30) * 1'000'000LL));
  auto p = page(&session);
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S14-08-resume")) == QStringLiteral("✓ 유효 · 남은 3시간 12분"); }, kWait))
      << text(p.get(), QStringLiteral("S14-08-resume")).toStdString();
  ASSERT_TRUE(signIn(now_us + (40 * 60 + 30) * 1'000'000LL));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S14-08-resume")) == QStringLiteral("✓ 유효 · 남은 40분"); }, kWait))
      << text(p.get(), QStringLiteral("S14-08-resume")).toStdString();
  ASSERT_TRUE(signIn(now_us + 30 * 1'000'000LL));  // 1분 미만 — 「남은 0분」 이 아니라(t183 de41 리뷰 MINOR)
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S14-08-resume")) == QStringLiteral("✓ 유효 · 남은 1분 미만"); }, kWait))
      << text(p.get(), QStringLiteral("S14-08-resume")).toStdString();
  ASSERT_TRUE(signIn(now_us - 60 * 1'000'000LL));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S14-08-resume")) == QStringLiteral("✕ 만료 · 전환 때 재인증"); }, kWait))
      << text(p.get(), QStringLiteral("S14-08-resume")).toStdString();
  ASSERT_TRUE(signIn(0));  // 옛 서버
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S14-08-resume")) == QStringLiteral("✓ 유효 · 남은 —"); }, kWait))
      << text(p.get(), QStringLiteral("S14-08-resume")).toStdString();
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
  EXPECT_EQ(text(p.get(), QStringLiteral("S14-07-text")), QStringLiteral("↻ 다른 노드로 전환 중…"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled());
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S14-06"))->toolTip(), QStringLiteral("전환 중 · 조작 잠김"));
  ASSERT_TRUE(test::finishSwitching(http_, session));
  ASSERT_TRUE(waitUntil([&] { return !banner->isVisible() && find<QPushButton>(p.get(), QStringLiteral("S14-06"))->isEnabled(); }, kWait));
}

TEST(StorageClusterInstall, RegistersSettingsPagesAndClusterLink) {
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
  // 노드 띠의 [이중화 보기] → 이중화 페이지
  emit storage->openCluster();
  EXPECT_EQ(window.currentSettingsPage(), QStringLiteral("cluster"));
  auto* cluster = qobject_cast<ClusterPage*>(window.settingsPage(QStringLiteral("cluster")));
  ASSERT_NE(cluster, nullptr);
  EXPECT_EQ(cluster->objectName(), QStringLiteral("S14"));
  EXPECT_FALSE(cluster->canManage());
}
