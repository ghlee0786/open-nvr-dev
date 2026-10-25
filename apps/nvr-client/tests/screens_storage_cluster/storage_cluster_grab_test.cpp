// 와이어프레임 대조용 화면 그림 — 주 창(1440×900 · AppBar · 설정 목록)에 S13 · S14 를 와이어프레임과 같은 가짜 데이터로 띄워 그린다.
// NVR_TEST_GRAB_DIR=<폴더> 면 PNG 를 남긴다(없으면 그리기만 해 깨지지 않는지 본다). 대화 상자는 주 창 그림 위에 덮개와 함께
// 얹어(캔버스의 scrim 자리 — 위에서 120px) 한 장으로 만든다. 기다림은 모두 조건 대기다.
#include <QCoreApplication>
#include <QDateTime>
#include <QEvent>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "screens/storage_cluster/cluster_page.h"
#include "screens/storage_cluster/storage_page.h"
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
constexpr double TB = 1e12, GB = 1e9;

qint64 nowUs() { return QDateTime::currentMSecsSinceEpoch() * 1000; }
// 오늘 hh:mm(지역 시각)의 UTC μs
qint64 todayAt(int h, int m, int days_ago = 0) {
  QDateTime t(QDate::currentDate().addDays(-days_ago), QTime(h, m));
  return t.toMSecsSinceEpoch() * 1000;
}

json volume(int id, const char* node, const char* path, const char* role, double cap, double used, const char* state = "active") {
  return {{"id", id}, {"node", node}, {"path", path}, {"role", role}, {"state", state}, {"capacity_bytes", cap}, {"used_bytes", used}, {"max_use_pct", 95}};
}

class GrabTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    json vols = json::array({volume(1, "NODE-A", "D:\\rec", "record", 36 * TB, 25.9 * TB), volume(2, "NODE-A", "F:\\rec2", "record", 12 * TB, 10.6 * TB),
                             volume(3, "NODE-A", "E:\\events", "event", 2 * TB, 0.62 * TB), volume(4, "NODE-A", "G:\\spare", "spare", 12 * TB, 0),
                             volume(5, "NODE-B", "D:\\rec", "record", 36 * TB, 25.6 * TB, "offline"),
                             volume(6, "NODE-B", "E:\\events", "event", 2 * TB, 0.60 * TB, "offline"),
                             volume(7, "archive-01", "H:\\archive", "event", 24 * TB, 9.8 * TB)});
    vols[0]["write_bps"] = 31e6;
    vols[1]["pruning"] = true;
    vols[4]["state_us"] = todayAt(13, 10);
    vols[5]["state_us"] = todayAt(13, 10);
    vols[6]["queued"] = 37;
    http_.route("GET", "/api/v1/storage/volumes", [vols](const auto&) { return Response::json(200, vols); });
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      json cams = json::array();
      const std::pair<const char*, double> list[] = {{"정문 PTZ-01", 4100}, {"주차 BulletCam6", 6800}, {"로비 DomeCam1", 2200}};
      int i = 0;
      for (const auto& [name, kbps] : list) {
        const std::string id = "c" + std::to_string(++i);
        cams.push_back({{"id", id}, {"name", name}, {"record_profile", "p1"}, {"media_profiles", json::array({{{"token", "p1"}, {"bitrate_kbps", kbps}}})},
                        {"recording", {{"retention_days", 30}}}});
      }
      return Response::json(200, cams);
    });
    http_.route("GET", "/api/v1/cameras/", [](const auto&) { return Response::error(404, QStringLiteral("not_found"), QStringLiteral("x")); }, true);
    http_.route("GET", "/api/v1/storage/event-targets", [](const auto&) {
      return Response::json(200, json::array({{{"id", "evt-local-1"}, {"kind", "local"}, {"path", "E:\\events"}, {"state", "ok"}, {"cameras", 18},
                                               {"today_clips", 412}, {"today_bytes", 9.8 * GB}},
                                              {{"id", "archive-01"}, {"kind", "remote"}, {"url", "10.0.0.30"}, {"state", "retrying"}, {"queued", 37},
                                               {"queued_bytes", 1.8e8}, {"last_ok_us", todayAt(14, 30)}, {"buffer_bytes", 0.2 * GB},
                                               {"buffer_max_bytes", 20 * GB}}}));
    });
    http_.route("GET", "/api/v1/system/crypto", [](const auto&) {
      json tests = json::array();
      for (int i = 0; i < 14; ++i) tests.push_back({{"name", "kat" + std::to_string(i)}, {"ok", true}});
      return Response::json(200, {{"state", "APPROVED"},
                                  {"module", {{"name", "kcrypto"}, {"version", "1.0.0"}}},
                                  {"suite", "ARIA-256-GCM"},
                                  {"throughput_mbps", 612},
                                  {"load_pct", 9},
                                  {"selftest", {{"at_us", todayAt(9, 0)}, {"ok", true}, {"kind", "startup"}, {"tests", tests}}}});
    });
    http_.route("GET", "/api/v1/keys", [](const auto&) {
      return Response::json(200, {{"kwk_provider", "dpapi-machine"},
                                  {"kek", json::array({{{"id", "kek-2026-10"}, {"state", "active"}, {"created_us", todayAt(9, 0, 23)}, {"escrowed_us", todayAt(9, 0, 23)}}})},
                                  {"dek", {{"active", 1440}, {"shredded", 96}, {"today", 48}}},
                                  {"backups", json::array({{{"name", "keys-A-0715.nkb"}, {"created_us", todayAt(10, 0, 100)}, {"expires_us", todayAt(10, 0, 65)}}})}});
    });
    http_.route("GET", "/api/v1/storage/shred-log", [](const auto&) {
      return Response::json(200, json::array({{{"at_us", todayAt(0, 5)}, {"day", "09-22"}, {"cameras", 48}, {"files", 1152}, {"deks", 48}, {"reason", "retention"}},
                                              {{"at_us", todayAt(0, 5, 1)}, {"day", "09-21"}, {"cameras", 48}, {"files", 1149}, {"deks", 48}, {"reason", "retention"}},
                                              {{"at_us", todayAt(13, 40, 2)}, {"reason", "volume_full"}, {"camera_name", "주차 BulletCam6"}, {"hours", 2}}}));
    });
    status_ = {{"node", "A"},
               {"name", "NODE-A"},
               {"role", "active"},
               {"epoch", 7},
               {"oplog_seq", 18422},
               {"url", "nvr-a.site.local · 10.0.0.11"},
               {"witness", "10.0.0.1:443"},
               {"witness_name", "코어 스위치"},
               {"witness_reach", {{"A", true}, {"B", true}}},
               {"cameras", 48},
               {"live_relay", 19},
               {"cpu_pct", 23},
               {"rx_mbps", 312},
               {"write_mbs", 39},
               {"lease_remaining_ms", 4200},
               {"lease_ms", 5000},
               {"replication", {{"lag_seq", 0}, {"lag_ms", 200}}},
               {"placement", {{"failover", 42}, {"dual", 6}, {"dual_names", "정문 · 금고 · 서버실"}, {"edge_backfill", 29}, {"session_over", 0}, {"session_limited", 3}, {"gop_long", 9}}},
               {"archive", {{"name", "archive-01"}, {"url", "10.0.0.30"}, {"queued", 37}}},
               {"clients", 6},
               {"history", json::array({{{"at_us", todayAt(3, 12, 12)}, {"kind", "failover"}, {"from", "A"}, {"to", "B"}, {"epoch", 6},
                                         {"detect_ms", 6100}, {"resume_ms", 2300}, {"gap_cameras", 42}, {"gap_avg_ms", 8900}, {"cause", "NODE-A 전원 장애"}},
                                        {{"at_us", todayAt(9, 30, 12)}, {"kind", "switchover"}, {"mode", "overlap"}, {"from", "B"}, {"to", "A"},
                                         {"epoch", 7}, {"overlap_ms", 30000}, {"cause", "복구 후 되돌림"}}})},
               {"peers", json::array({{{"node", "B"}, {"name", "NODE-B"}, {"role", "standby"}, {"epoch", 7}, {"oplog_seq", 18422},
                                       {"url", "nvr-b.site.local · 10.0.0.12"}, {"heartbeat_rtt_ms", 0.4}, {"heartbeat_failures", 0},
                                       {"cameras_dual", 6}, {"cameras_standby", 42}, {"cpu_pct", 6}, {"rx_mbps", 41}, {"can_promote", true}}})}};
    http_.route("GET", "/api/v1/cluster/status", [this](const auto&) {
      json s = status_;
      s["peers"][0]["last_ok_us"] = peer_up_ ? nowUs() : nowUs() - 60'000'000;
      return Response::json(200, s);
    });
    http_.route("POST", "/api/v1/keys/backup", [](const auto&) {
      return Response::json(200, {{"name", "keys-A-20261023T140000.nkb"}, {"created_us", nowUs()}, {"expires_us", nowUs()},
                                  {"sha256", "3f9a00112233445566778899aabbccddeeff00112233445566778899aabbc21e"}});
    });
    rest_.setBaseUrl(http_.url());
    // 이 PC 연결(S14-08) — 두 노드를 알리는 로그인. NODE-B 주소는 전환 때만 쓰므로 닿지 않는 이름(.invalid)이다.
    http_.route("POST", "/api/v1/auth/login", [this](const auto&) {
      return Response::json(200, {{"token", "tok"},
                                  {"user", {{"id", "u1"}, {"username", "admin"}}},
                                  {"permissions", json::array({"storage.manage", "system.config", "cluster.manage"})},
                                  {"cluster", {{"nodes", json::array({{{"id", "A"}, {"url", http_.url().toString().toStdString()}, {"role", "active"}},
                                                                      {{"id", "B"}, {"url", "http://nvr-b.invalid"}, {"role", "standby"}}})}}}});
    });
    http_.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
    session_.login({http_.url().toString()}, QStringLiteral("admin"), QStringLiteral("pw"));
    ASSERT_TRUE(waitUntil([&] { return session_.state() == net::SessionManager::State::Online; }, kWait));
    window_.resize(1440, 900);
    screens::installStorageCluster({&session_, &rest_, nullptr, nullptr, &registry_, &window_, nullptr, nullptr, &host_});
    window_.show();
  }

  static QString dir() { return qEnvironmentVariable("NVR_TEST_GRAB_DIR"); }

  // 주 창 + (있으면) 대화 상자를 덮개 위에 얹은 한 장. 보이는 레이아웃에 새로 더한 위젯은 다음 이벤트 루프에서 보이므로
  // probe 가 보일 때까지 조건 대기한 뒤 그린다.
  void save(const QString& name, QWidget* dialog = nullptr, QWidget* probe = nullptr) {
    if (probe) ASSERT_TRUE(waitUntil([&] { return probe->isVisible(); }, kWait)) << name.toStdString();
    if (dialog) ASSERT_TRUE(waitUntil([&] { return dialog->isVisible(); }, kWait)) << name.toStdString();
    // 미뤄 둔 레이아웃 계산을 지금 끝낸다(시간을 기다리지 않는다)
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    QCoreApplication::processEvents();
    QImage shot = window_.grab().toImage();
    ASSERT_FALSE(shot.isNull());
    if (dialog) {
      QPainter p(&shot);
      const qreal dpr = shot.devicePixelRatio();
      p.fillRect(QRectF(0, 0, shot.width() / dpr, shot.height() / dpr), ui::themeColor(ui::ThemeManager::instance().theme(), u"sh"));
      const QImage d = dialog->grab().toImage();
      p.drawImage(QPointF((window_.width() - dialog->width()) / 2.0, 120), d);
    }
    if (!dir().isEmpty()) shot.save(dir() + QLatin1Char('/') + name + QStringLiteral(".png"));
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  json status_;
  bool peer_up_ = true;
  net::SessionManager session_;
  ui::MainWindow window_;
  actions::ActionRegistry registry_;
  screens::ScreenHost host_{&window_, &registry_};
};

bool ready(QWidget* root, const char* name) {
  auto* s = root->findChild<ui::kit::ScreenState*>(QString::fromLatin1(name));
  return s && s->state() == SState::Ready;
}

}  // namespace

TEST_F(GrabTest, Storage) {
  peer_up_ = false;  // 캔버스 처음 상태 — NODE-B 꺼짐
  host_.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("storage")}});
  auto* p = qobject_cast<StoragePage*>(window_.settingsPage(QStringLiteral("storage")));
  ASSERT_NE(p, nullptr);
  ASSERT_TRUE(waitUntil([&] { return ready(p, "S13-01-state") && ready(p, "S13-02-state") && ready(p, "S13-03-state") && ready(p, "S13-04-state-box") &&
                                     ready(p, "S13-05-state") && ready(p, "S13-06-state") && p->node() == QStringLiteral("NODE-A"); },
                        kWait));
  ASSERT_TRUE(waitUntil([&] { return p->findChild<QWidget*>(QStringLiteral("S13-01-vol-4")) && p->findChild<QWidget*>(QStringLiteral("S13-06-row-2")); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return p->findChild<QWidget*>(QStringLiteral("S13-01-vol-4"))->isVisible(); }, kWait));
  save(QStringLiteral("s13-storage"), nullptr, p->findChild<QWidget*>(QStringLiteral("S13-06-row-2")));

  // 볼륨 제거(v.remove — G:\spare)
  QDialog* rm = p->askRemoveVolume(QStringLiteral("4"));
  ASSERT_NE(rm, nullptr);
  save(QStringLiteral("s13-remove"), rm);
  rm->reject();

  // KEK 교체 2단계 — NODE-B 응답 없음(✕ 적용 안 함)
  QDialog* pass = p->askChangeKek();
  ASSERT_NE(pass, nullptr);
  save(QStringLiteral("s13-pass-1"), pass);
  pass->findChild<QLineEdit*>(QStringLiteral("S13-05-pass-reason"))->setText(QStringLiteral("정기 교체"));
  pass->findChild<QLineEdit*>(QStringLiteral("S13-05-pass-password"))->setText(QStringLiteral("pw"));
  pass->findChild<QPushButton*>(QStringLiteral("S13-05-pass-next"))->click();
  ASSERT_TRUE(waitUntil([&] { return pass->findChild<QWidget*>(QStringLiteral("S13-05-pass-fail"))->isVisible(); }, kWait));
  save(QStringLiteral("s13-pass-2"), pass, pass->findChild<QWidget*>(QStringLiteral("S13-05-pass-node-1")));
  pass->reject();

  // 키 백업 2단계(만든 뒤 · 시험 복호화 전)
  QDialog* bk = p->askBackup();
  ASSERT_NE(bk, nullptr);
  bk->findChild<QLineEdit*>(QStringLiteral("S13-05-backup-password"))->setText(QStringLiteral("pw"));
  bk->findChild<QPushButton*>(QStringLiteral("S13-05-backup-make"))->click();
  ASSERT_TRUE(waitUntil([&] { return bk->property("step").toInt() == 2; }, kWait));
  save(QStringLiteral("s13-backup-2"), bk, bk->findChild<QWidget*>(QStringLiteral("S13-05-backup-test")));
  bk->reject();

  // 노드 B 고름(n.pick) — 연결 안 됨 띠 · 흐림
  p->setNode(QStringLiteral("NODE-B"));
  save(QStringLiteral("s13-node-b"), nullptr, p->findChild<QWidget*>(QStringLiteral("S13-01-vol-6")));
}

TEST_F(GrabTest, Cluster) {
  host_.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("cluster")}});
  auto* p = qobject_cast<ClusterPage*>(window_.settingsPage(QStringLiteral("cluster")));
  ASSERT_NE(p, nullptr);
  ASSERT_TRUE(waitUntil([&] { return ready(p, "S14-state") && p->switchTarget() == QStringLiteral("NODE-B"); }, kWait));
  // 이 PC 연결 — 노드 id(A)를 상태의 이름(NODE-A)으로 · 노드 목록은 로그인 응답 순서
  auto label = [&](const char* name) { return p->findChild<QLabel*>(QString::fromLatin1(name))->text(); };
  EXPECT_EQ(label("S14-08-node"), QStringLiteral("NODE-A · 평문(개발)"));
  EXPECT_EQ(label("S14-08-resume"), QStringLiteral("✓ 유효 · 메모리에만"));
  EXPECT_EQ(label("S14-08-order"), QStringLiteral("A → B"));
  save(QStringLiteral("s14-cluster"), nullptr, p->findChild<QWidget*>(QStringLiteral("S14-05-row-1")));
  QDialog* dlg = p->askSwitchover();
  ASSERT_NE(dlg, nullptr);
  save(QStringLiteral("s14-cluster-dialog"), dlg);
  dlg->reject();
  // 서버가 알린 전환 진행(startRun 뒤 run) · 독립 운영(view indep)
  status_["switching"] = {{"to", "NODE-B"}, {"rec_done", 31}, {"rec_total", 42}, {"relogin_done", 4}, {"relogin_total", 6}};
  ASSERT_TRUE(waitUntil([&] { return p->findChild<QWidget*>(QStringLiteral("S14-07"))->property("mode").toString() == QStringLiteral("switching"); }, kWait));
  save(QStringLiteral("s14-cluster-run"), nullptr, p->findChild<QWidget*>(QStringLiteral("S14-07")));
  status_.erase("switching");
  status_["independent"] = {{"since_us", nowUs() - 130'000'000}};
  ASSERT_TRUE(waitUntil([&] { return p->findChild<QWidget*>(QStringLiteral("S14-07"))->property("mode").toString() == QStringLiteral("independent"); }, kWait));
  save(QStringLiteral("s14-cluster-indep"), nullptr, p->findChild<QWidget*>(QStringLiteral("S14-07-chips")));
}
