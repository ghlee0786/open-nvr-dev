// 저장소 · 키(S13) 화면 시험 — 가짜 REST 로 구역 채움(볼륨 · 보존 예측 · 이벤트 저장 대상 · 암호 모듈 · 키 · 파기 기록) ·
// 와이어프레임 Storage.dc.html 의 핸들러 22개(노드 고르기 · 볼륨 제거 · 자가시험 · KEK 교체 3단계 · 키 백업 2단계 · 닫기들) 상태 전환 ·
// 볼륨 추가 · 마지막 녹화 볼륨 불가 · 서버 준비 중 · 권한 없음(비활성 + 툴팁) · 서버 전환 중 잠김을 본다. 기다림은 모두 조건 대기다.
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalSpy>
#include <QToolButton>
#include <gtest/gtest.h>

#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/storage_cluster/storage_page.h"
#include "session_fixture.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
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

class StoragePageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    volumes_ = json::array({{{"id", 1}, {"path", "D:\\nvr\\rec1"}, {"role", "record"}, {"state", "active"}, {"capacity_bytes", 4e12},
                             {"used_bytes", 2.4e12}, {"max_use_pct", 95}},
                            {{"id", 2}, {"path", "E:\\events"}, {"role", "event"}, {"state", "active"}, {"capacity_bytes", 1e12}, {"used_bytes", 1e11}},
                            {{"id", 3}, {"path", "F:\\spare"}, {"role", "spare"}, {"state", "active"}, {"capacity_bytes", 2e12}, {"used_bytes", 0}}});
    http_.route("GET", "/api/v1/storage/volumes", [this](const auto&) {
      if (volumes_status_ != 200) return Response::error(volumes_status_, QStringLiteral("x"), QStringLiteral("x"));
      return Response::json(200, volumes_);
    });
    http_.route("POST", "/api/v1/storage/volumes", [this](const FakeHttpServer::Request& r) {
      if (add_status_ != 200) return Response::error(add_status_, QStringLiteral("conflict"), QStringLiteral("경로에 쓸 수 없다"));
      json v = r.json();
      v["id"] = 4;
      v["state"] = "active";
      volumes_.push_back(v);
      return Response::json(200, v);
    });
    // drain · DELETE — /api/v1/storage/volumes/<id>[/drain]
    for (const char* method : {"POST", "DELETE"})
      http_.route(method, "/api/v1/storage/volumes/", [this](const auto&) {
        if (remove_status_ != 202) return Response::error(remove_status_, QStringLiteral("no_target_volume"), QStringLiteral("받을 볼륨 없음"));
        return Response::json(202, {{"state", "draining"}, {"open_files", 2}});
      }, true);
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "a"},
                                               {"name", "정문 PTZ-01"},
                                               {"record_profile", "p1"},
                                               {"media_profiles", json::array({{{"token", "p1"}, {"bitrate_kbps", 4096}}})},
                                               {"recording", {{"retention_days", 30}}}},
                                              {{"id", "b"}, {"name", "로비"}, {"recording", {{"retention_days", 30}}}}}));
    });
    // 실측 비트레이트 — a 는 8 Mbps(설정 4 Mbps 보다 크다), b 는 4 Mbps
    http_.route("GET", "/api/v1/cameras/", [](const FakeHttpServer::Request& r) {
      const double kbps = r.path.contains(QStringLiteral("/a/")) ? 8000 : 4000;
      return Response::json(200, {{"channels", {{"record", {{"state", "streaming"}, {"stats", {{"bitrate_kbps", kbps}}}}}}}});
    }, true);
    http_.route("GET", "/api/v1/storage/event-targets", [this](const auto&) {
      if (targets_status_ != 200) return Response::error(targets_status_, QStringLiteral("x"), QStringLiteral("x"));
      // 서버 꼴 그대로(811b · routes_storage.cpp eventTargets): {items:[{id, kind, config, state}]} — 전송기가 없어 늘 inactive
      if (targets_inactive_)
        return Response::json(
            200, {{"items", json::array({{{"id", "evt-local-1"}, {"kind", "local"}, {"config", {{"name", "로컬 이벤트"}, {"path", "E:\\events"}}}, {"state", "inactive"}},
                                         {{"id", "archive-02"}, {"kind", "remote"}, {"config", {{"name", "보관 서버"}, {"url", "https://10.0.0.31:7444"}}}, {"state", "inactive"}}})}});
      return Response::json(200, json::array({{{"id", "evt-local-1"}, {"kind", "local"}, {"path", "E:\\events"}, {"state", "ok"}, {"cameras", 2},
                                               {"today_clips", 412}, {"today_bytes", 9.8e9}},
                                              {{"id", "archive-01"}, {"kind", "remote"}, {"url", "https://10.0.0.30:7444"}, {"state", "retrying"},
                                               {"queued", 37}, {"queued_bytes", 1.8e8}, {"buffer_bytes", 2e8}, {"buffer_max_bytes", 2e10}}}));
    });
    http_.route("POST", "/api/v1/storage/event-targets/archive-01/retry", [](const auto&) { return Response::json(200, json::object()); });
    http_.route("GET", "/api/v1/system/crypto", [this](const auto&) {
      json tests = json::array();
      for (int i = 0; i < 15; ++i) tests.push_back({{"name", "kat" + std::to_string(i)}, {"ok", true}});
      if (selftest_pending_) tests.back()["ok"] = nullptr;  // 서버: 아직 안 한 항목은 ok null(routes_crypto.cpp selftestItems)
      return Response::json(200, {{"state", ss(crypto_state_)},
                                  {"module", {{"name", "kcrypto"}, {"version", "1.0.0"}}},
                                  {"suite", "ARIA-256-GCM"},
                                  {"throughput_mbps", 612},
                                  {"load_pct", 9},
                                  {"last_error", "KAT ARIA 실패"},
                                  {"selftest", {{"at_us", 1'700'000'000'000'000}, {"ok", crypto_state_ == QLatin1String("APPROVED")}, {"tests", tests}}}});
    });
    http_.route("POST", "/api/v1/system/crypto/selftest", [](const auto&) { return Response::json(200, {{"ok", true}}); });
    http_.route("POST", "/api/v1/system/crypto/reinit", [](const auto&) { return Response::json(200, {{"state", "APPROVED"}, {"recording_resumed", true}}); });
    http_.route("GET", "/api/v1/keys", [this](const auto&) {
      if (keys_status_ != 200) return Response::error(keys_status_, QStringLiteral("x"), QStringLiteral("x"));
      json k = {{"kwk_provider", "dpapi-machine"},
                {"kek", json::array({{{"id", "kek-2026-10"}, {"state", "active"}, {"created_us", 1'700'000'000'000'000}, {"escrowed_us", 0}}})},
                {"dek", {{"active", 1440}, {"shredded", 48}}},
                {"backups", backups_}};
      if (kek_match_ && peer_up_) k["kek_match"] = true;  // 서버 계약 추가 필요 — 두 노드가 살아 있을 때만 비교한다
      return Response::json(200, k);
    });
    http_.route("PUT", "/api/v1/keys/kek", [this](const auto&) {
      if (kek_status_ != 200) return Response::error(kek_status_, QStringLiteral("internal"), QStringLiteral("노드 B 준비 실패"));
      return Response::json(200, {{"job", "j1"}, {"state", "escrow_required"}, {"done_rows", 1440}, {"total_rows", 1440}});
    });
    http_.route("POST", "/api/v1/keys/backup", [this](const auto&) {
      json b = {{"name", "keys-A-20261025T120000.nkb"}, {"created_us", nowUs()}, {"expires_us", 1'761'000'000'000'000}};
      backups_.push_back(b);
      b["sha256"] = "3f9a00112233445566778899aabbccddeeff00112233445566778899aabbc21e";
      return Response::json(200, b);
    });
    http_.route("POST", "/api/v1/keys/backup/verify", [this](const auto&) {
      if (verify_status_ != 200) return Response::error(verify_status_, QStringLiteral("not_found"), QStringLiteral("x"));
      return Response::json(200, {{"ok", true}, {"camera_name", "정문 PTZ-01"}, {"segment_us", 1'761'000'000'000'000}});
    });
    http_.route("GET", "/api/v1/storage/shred-log", [this](const auto&) {
      if (shred_status_ != 200) return Response::error(shred_status_, QStringLiteral("x"), QStringLiteral("x"));
      return Response::json(200, json::array({{{"at_us", 1'761'000'000'000'000}, {"day", "09-22"}, {"cameras", 48}, {"files", 1152}, {"deks", 48}, {"reason", "retention"}},
                                              {{"at_us", 1'760'900'000'000'000}, {"reason", "volume_full"}, {"camera_name", "주차 BulletCam6"}, {"hours", 2}}}));
    });
    http_.route("GET", "/api/v1/cluster/status", [this](const auto&) {
      if (cluster_status_ != 200) return Response::error(cluster_status_, QStringLiteral("not_found"), QStringLiteral("x"));
      json s = {{"node", "A"}, {"name", "NODE-A"}, {"role", "active"}, {"epoch", 7},
                {"peers", json::array({{{"node", "B"}, {"name", "NODE-B"}, {"role", "standby"}, {"last_ok_us", peer_up_ ? nowUs() : nowUs() - 60'000'000}}})}};
      return Response::json(200, s);
    });
    rest_.setBaseUrl(http_.url());
  }

  std::unique_ptr<StoragePage> page(net::SessionManager* session = nullptr) {
    auto p = std::make_unique<StoragePage>(StoragePage::Deps{session ? session->rest() : &rest_, session});
    p->resize(1440, 900);
    p->show();
    EXPECT_TRUE(waitUntil([&] { return ready(p.get(), "S13-01-state") && ready(p.get(), "S13-02-state") && ready(p.get(), "S13-05-state"); }, kWait));
    return p;
  }

  template <class T = QWidget>
  static T* find(QObject* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static bool ready(QWidget* root, const char* name) {
    auto* s = root->findChild<ui::kit::ScreenState*>(QString::fromLatin1(name));
    return s && s->state() == SState::Ready;
  }
  static QString text(QObject* root, const QString& name) { return find<QLabel>(root, name)->text(); }
  static bool shown(QObject* root, const QString& name) {
    auto* w = root->findChild<QWidget*>(name);
    return w && w->isVisible();
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  json volumes_, backups_ = json::array();
  int volumes_status_ = 200, add_status_ = 200, targets_status_ = 200, keys_status_ = 200, kek_status_ = 200, verify_status_ = 200,
      shred_status_ = 200, cluster_status_ = 200, remove_status_ = 202;
  bool peer_up_ = true, kek_match_ = false;
  QString crypto_state_ = QStringLiteral("APPROVED");
  bool selftest_pending_ = false;
  bool targets_inactive_ = false;
};

}  // namespace

TEST_F(StoragePageTest, LoadsAllSectionsLikeWireframe) {
  auto p = page();
  EXPECT_EQ(p->objectName(), QStringLiteral("S13"));
  ASSERT_EQ(p->volumes().size(), 3);
  // 볼륨: 경로 + "역할 · 용량" · 사용 "2.4 / 4 TB · 60%" · 상태 기호 + 글자
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-role-1")), QStringLiteral("녹화 · 4 TB"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-used-1")), QStringLiteral("2.4 / 4 TB · 60%"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-state-1")), QStringLiteral("● 정상"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-state-3")), QStringLiteral("○ 대기 · 고장 시 자동 전환"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-used-3")), QStringLiteral("대기"));
  EXPECT_DOUBLE_EQ(find<QWidget>(p.get(), QStringLiteral("S13-01-bar-1"))->property("pct").toDouble(), 60.0);
  // 노드를 모르는 볼륨뿐이면 노드 고르기는 숨긴다
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S13-node"))->isVisible());
  // 보존 예측(읽기 전용 표): 실측 8 Mbps + 4 Mbps × 30일 = 3.89 TB > 녹화 볼륨 3.8 TB(95%) → 부족
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-02-avg-a")) == QStringLiteral("8.0 Mbps"); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-02-avg-b")) == QStringLiteral("4.0 Mbps"); }, kWait));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-02-days-a")), QStringLiteral("30일"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S13-02-est-a"))->property("estimate").toString(), QStringLiteral("short"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-02-est-a")).startsWith(QStringLiteral("▲ 29일 · 부족")));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S13-02-total"))->property("shortfall").toBool());
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-02-total")).contains(QStringLiteral("2대 · 하루")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-02-total")).contains(QStringLiteral("30일 3.89 TB / 보유 3.80 TB")));
  // 이벤트 저장 대상: 상자 · 상태 줄 · 재시도 상자의 [다시 시도]
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-03-state"); }, kWait));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-03-state-evt-local-1")), QStringLiteral("✓ 정상 · 2대 · 오늘 412개 · 9.8 GB"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-03-state-archive-01")), QStringLiteral("▲ 재시도 중 · 대기 37개 180 MB"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-03-detail-archive-01")), QStringLiteral("버퍼 200 MB / 20.0 GB"));
  EXPECT_EQ(find<QWidget>(p.get(), QStringLiteral("S13-03-target-archive-01"))->property("box").toString(), QStringLiteral("warn"));
  EXPECT_NE(p->findChild<QPushButton*>(QStringLiteral("S13-03-retry-archive-01")), nullptr);
  EXPECT_EQ(p->findChild<QPushButton*>(QStringLiteral("S13-03-retry-evt-local-1")), nullptr);  // 로컬 · 정상은 다시 시도 없음
  // 암호 모듈: 머리 오른쪽 상태 · 모듈 · 자가시험 · 스위트 · 처리량
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-04-state-box"); }, kWait));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-04-state")), QStringLiteral("● APPROVED"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-04-module")), QStringLiteral("kcrypto 1.0.0"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-04-selftest")).startsWith(QStringLiteral("통과 · ")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-04-selftest")).endsWith(QStringLiteral("시동 · KAT 15")));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-04-suite")), QStringLiteral("ARIA-256-GCM"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-04-throughput")), QStringLiteral("612 MB/s · 부하 9%"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S13-04-run"))->text(), QStringLiteral("자가시험 실행"));
  // 키: KEK · 두 노드(피어 정상 · 서버가 일치를 주지 않음) · 에스크로 없음 · DEK · 보관 · 백업
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-05-kek")), QStringLiteral("kek-2026-10"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-05-kek-state")).contains(QStringLiteral("▲ 에스크로 없음")));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-05-dek")), QStringLiteral("1,440개 · 파기 48"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-05-store")).startsWith(QStringLiteral("DPAPI")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-05-backup")).startsWith(QStringLiteral("▲ 백업 없음")));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S13-05-pass"))->text(), QStringLiteral("KEK 교체"));
  // 파기 기록
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-06-state"); }, kWait));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-06-row-0")).endsWith(QStringLiteral(" · 09-22 · 48대 · 1,152 파일 · DEK 48")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-06-row-1")).startsWith(QStringLiteral("▲ ")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-06-row-1")).endsWith(QStringLiteral(" · 용량 선삭제 · 주차 BulletCam6 · 2시간")));
  // 용량 선삭제 줄은 기호만이 아니라 줄 전체가 evt(와이어프레임), 보존 파기 줄은 tx2 — 실제로 칠해진 글자색을 본다
  auto* early = find<QLabel>(p.get(), QStringLiteral("S13-06-row-1"));
  auto* normal = find<QLabel>(p.get(), QStringLiteral("S13-06-row-0"));
  EXPECT_EQ(early->property("shred").toString(), QStringLiteral("early"));
  EXPECT_EQ(early->property("tone").toString(), QStringLiteral("warn"));
  early->ensurePolished();
  normal->ensurePolished();
  auto& tm = ui::ThemeManager::instance();
  EXPECT_EQ(early->palette().color(QPalette::WindowText), tm.color(u"evt"));
  EXPECT_EQ(normal->palette().color(QPalette::WindowText), tm.color(u"tx2"));
}

// U-046 ui(t17v 헤드리스 분류 · 총괄 18:3x): 서버 GET /storage/volumes · /storage/event-targets 의 실제 모양
// {items:[…]}(routes_storage.cpp) — 볼륨은 total_bytes · free_bytes, 이벤트 대상은 {id, kind, config}. 화면이 배열 · capacity_bytes ·
// used_bytes · {targets} 만 읽어 녹화 중인데 「볼륨이 없습니다」 였다.
TEST_F(StoragePageTest, ReadsServerItemsShape) {
  http_.route("GET", "/api/v1/storage/volumes", [](const auto&) {
    return Response::json(200, {{"items", json::array({{{"id", 1}, {"path", "D:\\nvr\\rec1"}, {"role", "record"}, {"max_use_pct", 95},
                                                         {"reserve_gb", 20}, {"state", "active"}, {"state_us", 0},
                                                         {"total_bytes", 4e12}, {"free_bytes", 1.6e12}, {"free_pct", 40}}})}});
  });
  http_.route("GET", "/api/v1/storage/event-targets", [](const auto&) {
    return Response::json(200, {{"items", json::array({{{"id", "evt-local-1"}, {"kind", "local"}, {"config", {{"path", "E:\\events"}}}}})}});
  });
  auto p = page();
  ASSERT_EQ(p->volumes().size(), 1);
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-role-1")), QStringLiteral("녹화 · 4 TB"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-used-1")), QStringLiteral("2.4 / 4 TB · 60%"));
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-03-state"); }, kWait));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-03-where-evt-local-1")), QStringLiteral("E:\\events"));
}

TEST_F(StoragePageTest, RetentionEstimateIsPerVolumeSoOneCameraCanBeShort) {
  // 카메라는 녹화 볼륨 하나에 고정된다(PRD R2.6) — 꽉 찬 볼륨의 카메라만 ▲ 부족, 다른 볼륨의 카메라는 ✓(와이어프레임 ✓ · ▲ · ✓)
  volumes_ = json::array({{{"id", 1}, {"path", "D:\\rec"}, {"role", "record"}, {"state", "active"}, {"capacity_bytes", 4e12}, {"used_bytes", 2e12},
                           {"max_use_pct", 95}, {"cameras", json::array({"a"})}, {"raid", "RAID6 8×6TB"}},
                          {{"id", 4}, {"path", "F:\\rec2"}, {"role", "record"}, {"state", "active"}, {"capacity_bytes", 1e12}, {"used_bytes", 0.9e12},
                           {"max_use_pct", 95}, {"cameras", json::array({"b"})}, {"pruning", true}}});
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-02-avg-b")) == QStringLiteral("4.0 Mbps"); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-02-avg-a")) == QStringLiteral("8.0 Mbps"); }, kWait));
  // a: 8 Mbps × 30일 = 2.59 TB ≤ 3.8 TB → ✓ 44일 · b: 4 Mbps × 30일 = 1.30 TB > 0.95 TB → ▲ 21일
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S13-02-est-a"))->property("estimate").toString(), QStringLiteral("ok"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-02-est-a")), QStringLiteral("✓ 44일"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S13-02-est-b"))->property("estimate").toString(), QStringLiteral("short"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-02-est-b")), QStringLiteral("▲ 21일 · 부족"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S13-02-total"))->property("shortfall").toBool());
  // RAID 설명을 주면 역할 줄에 쓴다
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-role-1")), QStringLiteral("녹화 · RAID6 8×6TB"));
}

TEST_F(StoragePageTest, NodePickSwitchesVolumesAndShowsDownBand) {
  // 핸들러 1 — n.pick
  volumes_ = json::array({{{"id", 1}, {"node", "NODE-A"}, {"path", "D:\\rec"}, {"role", "record"}, {"capacity_bytes", 36e12}, {"used_bytes", 25.9e12}},
                          {{"id", 2}, {"node", "NODE-A"}, {"path", "F:\\rec2"}, {"role", "record"}, {"capacity_bytes", 12e12}, {"used_bytes", 10.6e12},
                           {"pruning", true}},
                          {{"id", 5}, {"node", "NODE-B"}, {"path", "D:\\rec"}, {"role", "record"}, {"state", "offline"}, {"capacity_bytes", 36e12},
                           {"used_bytes", 25.6e12}, {"state_us", 1'761'000'000'000'000}},
                          {{"id", 7}, {"node", "archive-01"}, {"path", "H:\\archive"}, {"role", "event"}, {"capacity_bytes", 24e12}, {"used_bytes", 9.8e12},
                           {"queued", 37}}});
  peer_up_ = false;
  auto p = page();
  QSignalSpy cluster(p.get(), &StoragePage::openCluster);
  ASSERT_TRUE(waitUntil([&] { return find<QWidget>(p.get(), QStringLiteral("S13-node"))->isVisible(); }, kWait));
  EXPECT_EQ(p->nodes(), (QStringList{QStringLiteral("NODE-A"), QStringLiteral("NODE-B"), QStringLiteral("archive-01")}));
  EXPECT_EQ(p->node(), QStringLiteral("NODE-A"));  // 이중화 상태의 자기 노드
  ASSERT_TRUE(waitUntil([&] { return find<QToolButton>(p.get(), QStringLiteral("S13-node-0"))->text() == QStringLiteral("NODE-A ● Active"); }, kWait));
  EXPECT_EQ(find<QToolButton>(p.get(), QStringLiteral("S13-node-1"))->text(), QStringLiteral("NODE-B ○ 꺼짐"));
  EXPECT_TRUE(find<QToolButton>(p.get(), QStringLiteral("S13-node-0"))->isChecked());
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-state-2")), QStringLiteral("▲ 오래된 것부터 삭제 중"));
  EXPECT_EQ(p->findChild<QWidget*>(QStringLiteral("S13-01-vol-5")), nullptr);  // 다른 노드 볼륨은 안 보인다
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S13-nodeband"))->isVisible());
  // KEK 두 노드 확인 — B 가 꺼져 있으면 확인 불가
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-05-kek-state")).contains(QStringLiteral("▲ NODE-B 확인 불가")); }, kWait));

  find<QToolButton>(p.get(), QStringLiteral("S13-node-1"))->click();
  EXPECT_EQ(p->node(), QStringLiteral("NODE-B"));
  EXPECT_TRUE(p->nodeDown());
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S13-nodeband"))->isVisible());
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-nodeband-text")), QStringLiteral("○ NODE-B 연결 안 됨"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-nodeband-detail")).startsWith(QStringLiteral("마지막 값 표시")));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-state-5")), QStringLiteral("○ 알 수 없음"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-01-used-5")).endsWith(QStringLiteral(" 값")));
  EXPECT_TRUE(p->property("nodeDown").toBool());
  auto* rm = find<QToolButton>(p.get(), QStringLiteral("S13-01-remove-5"));
  EXPECT_FALSE(rm->isEnabled());
  EXPECT_EQ(rm->toolTip(), QStringLiteral("노드에 연결할 수 없습니다 · 마지막 값"));
  find<QPushButton>(p.get(), QStringLiteral("S13-nodeband-cluster"))->click();
  EXPECT_EQ(cluster.count(), 1);

  find<QToolButton>(p.get(), QStringLiteral("S13-node-2"))->click();
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-state-7")), QStringLiteral("● 정상 · 수신 대기 37"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S13-nodeband"))->isVisible());
  EXPECT_FALSE(p->property("nodeDown").toBool());
}

TEST_F(StoragePageTest, LastRecordVolumeCannotBeRemoved) {
  auto p = page();
  auto* last = find<QToolButton>(p.get(), QStringLiteral("S13-01-remove-1"));
  EXPECT_FALSE(last->isEnabled());
  EXPECT_EQ(last->toolTip(), QStringLiteral("마지막 녹화 볼륨은 제거할 수 없습니다"));
  EXPECT_EQ(p->askRemoveVolume(QStringLiteral("1")), nullptr);
  auto* spare = find<QToolButton>(p.get(), QStringLiteral("S13-01-remove-3"));
  EXPECT_TRUE(spare->isEnabled());
  EXPECT_EQ(spare->toolTip(), QStringLiteral("F:\\spare 볼륨 제거"));
}

TEST_F(StoragePageTest, RemoveVolumeDialogNeedsReasonAndPath) {
  // 핸들러 2(v.remove) · 20(✕) · 21(취소) · 22(제거)
  auto p = page();
  find<QToolButton>(p.get(), QStringLiteral("S13-01-remove-3"))->click();
  QPointer<QDialog> dlg = p->findChild<QDialog*>(QStringLiteral("S13-01-remove"));
  ASSERT_TRUE(dlg);
  ASSERT_TRUE(waitUntil([&] { return dlg->isVisible(); }, kWait));
  // 제목 = "볼륨 제거 · " + 경로(고정 폭 글꼴 span)
  EXPECT_TRUE(text(dlg, QStringLiteral("S13-01-remove-title")).startsWith(QStringLiteral("볼륨 제거 · <span")));
  EXPECT_TRUE(text(dlg, QStringLiteral("S13-01-remove-title")).contains(QStringLiteral(">F:\\spare</span>")));
  EXPECT_TRUE(text(dlg, QStringLiteral("S13-01-remove-impact")).startsWith(QStringLiteral("▲ ")));
  EXPECT_TRUE(find<QRadioButton>(dlg, QStringLiteral("S13-01-mode-drain"))->isChecked());
  // 열리면 첫 입력 칸(사유)에 초점 — 닫기(✕)가 아니다
  EXPECT_EQ(dlg->focusWidget(), find<QLineEdit>(dlg, QStringLiteral("S13-01-remove-reason")));
  // ✕ 로 닫힌다(아무것도 보내지 않는다)
  find<QToolButton>(dlg, QStringLiteral("S13-01-remove-close"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg.isNull(); }, kWait));
  // 취소로 닫힌다
  QPointer<QDialog> d2 = p->askRemoveVolume(QStringLiteral("3"));
  ASSERT_TRUE(d2);
  find<QPushButton>(d2, QStringLiteral("S13-01-remove-cancel"))->click();
  ASSERT_TRUE(waitUntil([&] { return d2.isNull(); }, kWait));
  EXPECT_TRUE(http_.requests("DELETE", QStringLiteral("/api/v1/storage/volumes/3")).isEmpty());
  // 제거: 사유 + 경로가 같아야 켜진다
  QPointer<QDialog> d3 = p->askRemoveVolume(QStringLiteral("3"));
  ASSERT_TRUE(d3);
  auto* ok = find<QPushButton>(d3, QStringLiteral("S13-01-remove-ok"));
  EXPECT_FALSE(ok->isEnabled());
  find<QLineEdit>(d3, QStringLiteral("S13-01-remove-reason"))->setText(QStringLiteral("디스크 교체"));
  find<QLineEdit>(d3, QStringLiteral("S13-01-remove-path"))->setText(QStringLiteral("F:\\spar"));
  EXPECT_FALSE(ok->isEnabled());
  EXPECT_EQ(ok->toolTip(), QStringLiteral("경로가 같아야 제거할 수 있습니다"));
  find<QLineEdit>(d3, QStringLiteral("S13-01-remove-path"))->setText(QStringLiteral("F:\\spare"));
  EXPECT_TRUE(ok->isEnabled());
  find<QRadioButton>(d3, QStringLiteral("S13-01-mode-detach"))->setChecked(true);
  ok->click();
  ASSERT_TRUE(waitUntil([&] { return d3.isNull(); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return !http_.requests("DELETE", QStringLiteral("/api/v1/storage/volumes/3")).isEmpty(); }, kWait));
  EXPECT_EQ(http_.requests("DELETE", QStringLiteral("/api/v1/storage/volumes/3")).front().json()["reason"], "디스크 교체");
  ASSERT_TRUE(waitUntil([&] { return shown(p.get(), QStringLiteral("S13-01-msg")); }, kWait));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-01-msg")).startsWith(QStringLiteral("✓ 목록에서 뺐습니다")));

  // 기본 방식 = 쓰기만 멈춤(drain)
  QPointer<QDialog> d4 = p->askRemoveVolume(QStringLiteral("2"));
  ASSERT_TRUE(d4);
  find<QLineEdit>(d4, QStringLiteral("S13-01-remove-reason"))->setText(QStringLiteral("점검"));
  find<QLineEdit>(d4, QStringLiteral("S13-01-remove-path"))->setText(QStringLiteral("E:\\events"));
  find<QPushButton>(d4, QStringLiteral("S13-01-remove-ok"))->click();
  ASSERT_TRUE(waitUntil([&] { return !http_.requests("POST", QStringLiteral("/api/v1/storage/volumes/2/drain")).isEmpty(); }, kWait));
  EXPECT_EQ(http_.requests("POST", QStringLiteral("/api/v1/storage/volumes/2/drain")).front().json()["reason"], "점검");
}

TEST_F(StoragePageTest, AddVolumePostsAndReloads) {
  auto p = page();
  auto* dlg = p->askAddVolume();
  ASSERT_NE(dlg, nullptr);
  auto* ok = find<QPushButton>(dlg, QStringLiteral("S13-01-add-ok"));
  EXPECT_FALSE(ok->isEnabled());  // 경로가 비면 추가할 수 없다
  find<QLineEdit>(dlg, QStringLiteral("S13-01-add-path"))->setText(QStringLiteral("G:\\rec2"));
  auto* role = find<QComboBox>(dlg, QStringLiteral("S13-01-add-role"));
  role->setCurrentIndex(role->findData(QStringLiteral("record")));
  ok->click();
  ASSERT_TRUE(waitUntil([&] { return p->volumes().size() == 4; }, kWait));
  const json body = http_.requests("POST", QStringLiteral("/api/v1/storage/volumes")).front().json();
  EXPECT_EQ(body["path"], "G:\\rec2");
  EXPECT_EQ(body["role"], "record");
  EXPECT_EQ(body["max_use_pct"], 95);
  EXPECT_EQ(body["reserve_gb"], 20);
  // 녹화 볼륨이 둘이 되면 처음 것도 뺄 수 있다
  EXPECT_TRUE(find<QToolButton>(p.get(), QStringLiteral("S13-01-remove-1"))->isEnabled());
}

TEST_F(StoragePageTest, AddVolumeFailureKeepsDialog) {
  add_status_ = 409;
  auto p = page();
  QPointer<QDialog> dlg = p->askAddVolume();
  ASSERT_TRUE(dlg);
  find<QLineEdit>(dlg, QStringLiteral("S13-01-add-path"))->setText(QStringLiteral("Z:\\x"));
  find<QPushButton>(dlg, QStringLiteral("S13-01-add-ok"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg && shown(dlg, QStringLiteral("S13-01-add-error")); }, kWait));
  EXPECT_TRUE(text(dlg, QStringLiteral("S13-01-add-error")).contains(QStringLiteral("경로에 쓸 수 없다")));
  EXPECT_TRUE(dlg->isVisible());
  EXPECT_EQ(find<QLineEdit>(dlg, QStringLiteral("S13-01-add-path"))->text(), QStringLiteral("Z:\\x"));  // 입력 유지
  dlg->reject();
}

TEST_F(StoragePageTest, KekChangeThreeStepsThenBackup) {
  // 핸들러 4(openPass) · 8(passNext) · 12(passApply) · 14(3 의 키 백업)
  auto p = page();
  find<QPushButton>(p.get(), QStringLiteral("S13-05-pass"))->click();
  QPointer<QDialog> dlg = p->findChild<QDialog*>(QStringLiteral("S13-05-pass"));
  ASSERT_TRUE(dlg);
  EXPECT_EQ(dlg->property("step").toInt(), 1);
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S13-05-pass-step-1"))->property("step").toString(), QStringLiteral("on"));
  EXPECT_TRUE(text(dlg, QStringLiteral("S13-05-pass-impact")).contains(QStringLiteral("DEK 1,440개")));
  auto* next = find<QPushButton>(dlg, QStringLiteral("S13-05-pass-next"));
  EXPECT_FALSE(next->isEnabled());
  find<QLineEdit>(dlg, QStringLiteral("S13-05-pass-reason"))->setText(QStringLiteral("정기 교체"));
  find<QLineEdit>(dlg, QStringLiteral("S13-05-pass-password"))->setText(QStringLiteral("pw"));
  EXPECT_TRUE(next->isEnabled());
  next->click();
  EXPECT_EQ(dlg->property("step").toInt(), 2);
  EXPECT_EQ(text(dlg, QStringLiteral("S13-05-pass-step-1")), QStringLiteral("✓ 1 입력"));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S13-05-pass-step-1"))->property("step").toString(), QStringLiteral("done"));
  ASSERT_TRUE(waitUntil([&] { return shown(dlg, QStringLiteral("S13-05-pass-apply")); }, kWait));
  EXPECT_EQ(text(dlg, QStringLiteral("S13-05-pass-node-1-state")), QStringLiteral("✓ 준비됨"));
  EXPECT_TRUE(shown(dlg, QStringLiteral("S13-05-pass-ready")));
  EXPECT_FALSE(shown(dlg, QStringLiteral("S13-05-pass-fail")));
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-apply"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg->property("step").toInt() == 3; }, kWait));
  const json body = http_.requests("PUT", QStringLiteral("/api/v1/keys/kek")).front().json();
  EXPECT_EQ(body["password"], "pw");
  EXPECT_EQ(body["reason"], "정기 교체");
  EXPECT_TRUE(text(dlg, QStringLiteral("S13-05-pass-done-text")).startsWith(QStringLiteral("✓ 적용됨")));
  EXPECT_TRUE(text(dlg, QStringLiteral("S13-05-pass-escrow")).startsWith(QStringLiteral("▲ 서버 콘솔에서 내보내기 필요")));
  EXPECT_EQ(text(dlg, QStringLiteral("S13-05-pass-backup-state")), QStringLiteral("▲ 새로 만들기 필요"));
  EXPECT_TRUE(find<QLineEdit>(dlg, QStringLiteral("S13-05-pass-password"))->text().isEmpty());  // 비밀번호를 남기지 않는다
  // 3 의 [키 백업] → 이 창을 닫고 키 백업 1단계
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-backup"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg.isNull(); }, kWait));
  QDialog* bk = p->findChild<QDialog*>(QStringLiteral("S13-05-backup-dialog"));
  ASSERT_NE(bk, nullptr);
  EXPECT_EQ(bk->property("step").toInt(), 1);
  bk->reject();
}

TEST_F(StoragePageTest, KekChangeWaitsForBothNodesAndRecheck) {
  // 핸들러 10(recheckB) · 9 · 11(2 단계 취소) · 6(✕) · 7(1 단계 취소) · 13(3 닫기)
  peer_up_ = false;
  kek_match_ = true;
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-05-kek-state")).contains(QStringLiteral("▲ NODE-B 확인 불가")); }, kWait));
  QPointer<QDialog> d1 = p->askChangeKek();
  ASSERT_TRUE(d1);
  find<QPushButton>(d1, QStringLiteral("S13-05-pass-cancel-1"))->click();
  ASSERT_TRUE(waitUntil([&] { return d1.isNull(); }, kWait));
  QPointer<QDialog> d0 = p->askChangeKek();
  find<QToolButton>(d0, QStringLiteral("S13-05-pass-close"))->click();
  ASSERT_TRUE(waitUntil([&] { return d0.isNull(); }, kWait));

  QPointer<QDialog> dlg = p->askChangeKek();
  ASSERT_TRUE(dlg);
  find<QLineEdit>(dlg, QStringLiteral("S13-05-pass-reason"))->setText(QStringLiteral("정기 교체"));
  find<QLineEdit>(dlg, QStringLiteral("S13-05-pass-password"))->setText(QStringLiteral("pw"));
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-next"))->click();
  ASSERT_TRUE(waitUntil([&] { return shown(dlg, QStringLiteral("S13-05-pass-fail")); }, kWait));
  EXPECT_EQ(text(dlg, QStringLiteral("S13-05-pass-node-1-state")), QStringLiteral("✕ 응답 없음 · 꺼짐"));
  EXPECT_TRUE(text(dlg, QStringLiteral("S13-05-pass-fail-text")).startsWith(QStringLiteral("✕ 적용 안 함")));
  EXPECT_FALSE(shown(dlg, QStringLiteral("S13-05-pass-apply")));
  EXPECT_TRUE(shown(dlg, QStringLiteral("S13-05-pass-recheck")));
  EXPECT_TRUE(http_.requests("PUT", QStringLiteral("/api/v1/keys/kek")).isEmpty());  // 아무것도 바꾸지 않았다
  // 2 단계엔 입력 칸이 없다 — 숨긴 칸의 초점이 닫기(✕)로 가지 않고 창이 갖는다(초점 고리 없음)
  EXPECT_EQ(dlg->focusWidget(), dlg.data());
  // B 가 돌아오면 다시 확인 → 적용 가능
  peer_up_ = true;
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-recheck"))->click();
  ASSERT_TRUE(waitUntil([&] { return shown(dlg, QStringLiteral("S13-05-pass-apply")); }, kWait));
  EXPECT_FALSE(shown(dlg, QStringLiteral("S13-05-pass-fail")));
  // recheckB 는 화면 전체의 nodeBUp 이다 — 키 카드의 두 노드 줄도 바뀐다(대화 상자를 닫기 전에)
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-05-kek-state")).contains(QStringLiteral("✓ 두 노드 일치")); }, kWait));
  EXPECT_FALSE(text(p.get(), QStringLiteral("S13-05-kek-state")).contains(QStringLiteral("확인 불가")));
  // 적용 실패 — 단계 · 입력 유지 + 다시 누를 수 있다(저장 실패 상태)
  kek_status_ = 500;
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-apply"))->click();
  ASSERT_TRUE(waitUntil([&] { return shown(dlg, QStringLiteral("S13-05-pass-fail")); }, kWait));
  EXPECT_TRUE(text(dlg, QStringLiteral("S13-05-pass-fail-text")).contains(QStringLiteral("노드 B 준비 실패")));
  EXPECT_EQ(dlg->property("step").toInt(), 2);
  EXPECT_TRUE(find<QPushButton>(dlg, QStringLiteral("S13-05-pass-apply"))->isEnabled());
  kek_status_ = 200;
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-apply"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg->property("step").toInt() == 3; }, kWait));
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-close-3"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg.isNull(); }, kWait));

  // 2 단계 취소
  QPointer<QDialog> d2 = p->askChangeKek();
  find<QLineEdit>(d2, QStringLiteral("S13-05-pass-reason"))->setText(QStringLiteral("x"));
  find<QLineEdit>(d2, QStringLiteral("S13-05-pass-password"))->setText(QStringLiteral("pw"));
  find<QPushButton>(d2, QStringLiteral("S13-05-pass-next"))->click();
  ASSERT_TRUE(waitUntil([&] { return shown(d2, QStringLiteral("S13-05-pass-apply")); }, kWait));
  find<QPushButton>(d2, QStringLiteral("S13-05-pass-cancel-2"))->click();
  ASSERT_TRUE(waitUntil([&] { return d2.isNull(); }, kWait));
  EXPECT_EQ(http_.requests("PUT", QStringLiteral("/api/v1/keys/kek")).size(), 2);
}

TEST_F(StoragePageTest, RecheckUpdatesNodePickAndDownBand) {
  // recheckB(nodeBUp = true) — 노드 고르기 "NODE-B ● Standby" · 연결 안 됨 띠가 걷힘 · KEK "✓ 두 노드 일치"
  auto nodes = [this](bool b_up) {
    volumes_ = json::array({{{"id", 1}, {"node", "NODE-A"}, {"path", "D:\\rec"}, {"role", "record"}, {"capacity_bytes", 36e12}, {"used_bytes", 25.9e12}},
                            {{"id", 5}, {"node", "NODE-B"}, {"path", "D:\\rec"}, {"role", "record"}, {"state", b_up ? "active" : "offline"},
                             {"capacity_bytes", 36e12}, {"used_bytes", 25.6e12}, {"state_us", 1'761'000'000'000'000}}});
  };
  nodes(false);
  peer_up_ = false;
  kek_match_ = true;
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return find<QToolButton>(p.get(), QStringLiteral("S13-node-1"))->text() == QStringLiteral("NODE-B ○ 꺼짐"); }, kWait));
  p->setNode(QStringLiteral("NODE-B"));
  ASSERT_TRUE(find<QWidget>(p.get(), QStringLiteral("S13-nodeband"))->isVisible());
  QPointer<QDialog> dlg = p->askChangeKek();
  ASSERT_TRUE(dlg);
  find<QLineEdit>(dlg, QStringLiteral("S13-05-pass-reason"))->setText(QStringLiteral("정기 교체"));
  find<QLineEdit>(dlg, QStringLiteral("S13-05-pass-password"))->setText(QStringLiteral("pw"));
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-next"))->click();
  ASSERT_TRUE(waitUntil([&] { return shown(dlg, QStringLiteral("S13-05-pass-fail")); }, kWait));
  nodes(true);
  peer_up_ = true;
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-recheck"))->click();
  ASSERT_TRUE(waitUntil([&] { return shown(dlg, QStringLiteral("S13-05-pass-apply")); }, kWait));
  // 대화 상자를 닫지 않아도 화면 뒤가 바뀐다
  ASSERT_TRUE(waitUntil([&] { return find<QToolButton>(p.get(), QStringLiteral("S13-node-1"))->text() == QStringLiteral("NODE-B ● Standby"); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return !find<QWidget>(p.get(), QStringLiteral("S13-nodeband"))->isVisible(); }, kWait));
  EXPECT_FALSE(p->nodeDown());
  EXPECT_EQ(p->node(), QStringLiteral("NODE-B"));  // 고른 노드는 그대로
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-05-kek-state")).contains(QStringLiteral("✓ 두 노드 일치")); }, kWait));
  EXPECT_TRUE(dlg->isVisible());
  dlg->reject();
}

TEST_F(StoragePageTest, KekChangeTakesKeyCardBackupOutOfTested) {
  // passApply: backedUp = false · tested = false — 옛 KEK 로 만든 백업은 시험을 통과했어도 확인 상태가 아니다
  backups_ = json::array({{{"name", "keys-A-old.nkb"}, {"created_us", nowUs() - 86'400'000'000LL}, {"verified_us", nowUs() - 3'600'000'000LL}}});
  auto p = page();
  auto* line = find<QLabel>(p.get(), QStringLiteral("S13-05-backup"));
  ASSERT_TRUE(waitUntil([&] { return line->property("backupState").toString() == QStringLiteral("tested"); }, kWait));
  EXPECT_TRUE(line->text().endsWith(QStringLiteral("시험 복호화 통과")));
  QPointer<QDialog> dlg = p->askChangeKek();
  ASSERT_TRUE(dlg);
  find<QLineEdit>(dlg, QStringLiteral("S13-05-pass-reason"))->setText(QStringLiteral("정기 교체"));
  find<QLineEdit>(dlg, QStringLiteral("S13-05-pass-password"))->setText(QStringLiteral("pw"));
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-next"))->click();
  ASSERT_TRUE(waitUntil([&] { return shown(dlg, QStringLiteral("S13-05-pass-apply")); }, kWait));
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-apply"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg->property("step").toInt() == 3; }, kWait));
  // 대화 상자 안("▲ 새로 만들기 필요")과 함께 키 카드도 확인 상태에서 빠진다(서버의 verified_us 가 남아 있어도)
  EXPECT_EQ(line->property("backupState").toString(), QStringLiteral("old_kek"));
  EXPECT_TRUE(line->text().startsWith(QStringLiteral("▲ ")));
  EXPECT_TRUE(line->text().endsWith(QStringLiteral("옛 KEK 백업 · 새로 만들기 필요")));
  // 3 의 [키 백업] → 새 백업을 만들면 "▲ 만듦 · 시험 복호화 전"
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-backup"))->click();
  QPointer<QDialog> bk = p->findChild<QDialog*>(QStringLiteral("S13-05-backup-dialog"));
  ASSERT_TRUE(bk);
  find<QLineEdit>(bk, QStringLiteral("S13-05-backup-password"))->setText(QStringLiteral("pw"));
  find<QPushButton>(bk, QStringLiteral("S13-05-backup-make"))->click();
  ASSERT_TRUE(waitUntil([&] { return bk->property("step").toInt() == 2; }, kWait));
  EXPECT_EQ(line->property("backupState").toString(), QStringLiteral("untested"));
  EXPECT_TRUE(line->text().endsWith(QStringLiteral("만듦 · 시험 복호화 전")));
  // 2 단계엔 입력 칸이 없다 — 닫기(✕)에 초점이 가지 않는다
  EXPECT_EQ(bk->focusWidget(), bk.data());
  bk->reject();
}

TEST_F(StoragePageTest, RemoveVolumeFailureKeepsDialogAndInput) {
  // 저장 실패 — 창을 닫지 않고 사유 · 경로 · 방식을 그대로 두고 다시 누른다
  remove_status_ = 409;
  auto p = page();
  QPointer<QDialog> dlg = p->askRemoveVolume(QStringLiteral("3"));
  ASSERT_TRUE(dlg);
  find<QLineEdit>(dlg, QStringLiteral("S13-01-remove-reason"))->setText(QStringLiteral("디스크 교체"));
  find<QLineEdit>(dlg, QStringLiteral("S13-01-remove-path"))->setText(QStringLiteral("F:\\spare"));
  find<QRadioButton>(dlg, QStringLiteral("S13-01-mode-detach"))->setChecked(true);
  auto* ok = find<QPushButton>(dlg, QStringLiteral("S13-01-remove-ok"));
  ok->click();
  ASSERT_TRUE(waitUntil([&] { return dlg && shown(dlg, QStringLiteral("S13-01-remove-error")); }, kWait));
  EXPECT_TRUE(text(dlg, QStringLiteral("S13-01-remove-error")).startsWith(QStringLiteral("✕ 제거 실패 · 받을 녹화 볼륨이 없습니다")));
  EXPECT_TRUE(dlg->isVisible());
  EXPECT_EQ(find<QLineEdit>(dlg, QStringLiteral("S13-01-remove-reason"))->text(), QStringLiteral("디스크 교체"));
  EXPECT_EQ(find<QLineEdit>(dlg, QStringLiteral("S13-01-remove-path"))->text(), QStringLiteral("F:\\spare"));
  EXPECT_TRUE(find<QRadioButton>(dlg, QStringLiteral("S13-01-mode-detach"))->isChecked());
  EXPECT_TRUE(ok->isEnabled());  // 다시 시도
  remove_status_ = 202;
  ok->click();
  ASSERT_TRUE(waitUntil([&] { return dlg.isNull(); }, kWait));
  EXPECT_EQ(http_.requests("DELETE", QStringLiteral("/api/v1/storage/volumes/3")).size(), 2);
  ASSERT_TRUE(waitUntil([&] { return shown(p.get(), QStringLiteral("S13-01-msg")); }, kWait));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-01-msg")).startsWith(QStringLiteral("✓ 목록에서 뺐습니다")));
}

TEST_F(StoragePageTest, KekChangeOnSingleNodeNeedsOnlyThisNode) {
  cluster_status_ = 404;  // 단일 구성 — /cluster/* 가 없다
  auto p = page();
  QPointer<QDialog> dlg = p->askChangeKek();
  find<QLineEdit>(dlg, QStringLiteral("S13-05-pass-reason"))->setText(QStringLiteral("정기 교체"));
  find<QLineEdit>(dlg, QStringLiteral("S13-05-pass-password"))->setText(QStringLiteral("pw"));
  find<QPushButton>(dlg, QStringLiteral("S13-05-pass-next"))->click();
  ASSERT_TRUE(waitUntil([&] { return shown(dlg, QStringLiteral("S13-05-pass-apply")); }, kWait));
  EXPECT_EQ(text(dlg, QStringLiteral("S13-05-pass-node-0-state")), QStringLiteral("✓ 준비됨 · 단일 구성"));
  dlg->reject();
}

TEST_F(StoragePageTest, BackupMakeThenTestDecrypt) {
  // 핸들러 5(openBackup) · 17(bkMake) · 19(runTest) · 18(닫기) · 15(✕) · 16(취소)
  auto p = page();
  QPointer<QDialog> d0 = p->askBackup();
  find<QToolButton>(d0, QStringLiteral("S13-05-backup-dialog-close"))->click();
  ASSERT_TRUE(waitUntil([&] { return d0.isNull(); }, kWait));
  QPointer<QDialog> d1 = p->askBackup();
  find<QPushButton>(d1, QStringLiteral("S13-05-backup-cancel"))->click();
  ASSERT_TRUE(waitUntil([&] { return d1.isNull(); }, kWait));

  find<QPushButton>(p.get(), QStringLiteral("S13-05-backup-run"))->click();
  QPointer<QDialog> dlg = p->findChild<QDialog*>(QStringLiteral("S13-05-backup-dialog"));
  ASSERT_TRUE(dlg);
  auto* make = find<QPushButton>(dlg, QStringLiteral("S13-05-backup-make"));
  EXPECT_FALSE(make->isEnabled());
  find<QLineEdit>(dlg, QStringLiteral("S13-05-backup-password"))->setText(QStringLiteral("pw"));
  make->click();
  ASSERT_TRUE(waitUntil([&] { return dlg->property("step").toInt() == 2; }, kWait));
  EXPECT_EQ(http_.requests("POST", QStringLiteral("/api/v1/keys/backup")).front().json()["password"], "pw");
  EXPECT_EQ(text(dlg, QStringLiteral("S13-05-backup-file")), QStringLiteral("keys-A-20261025T120000.nkb"));
  EXPECT_EQ(text(dlg, QStringLiteral("S13-05-backup-sha")), QStringLiteral("3f9a…c21e"));
  EXPECT_EQ(text(dlg, QStringLiteral("S13-05-backup-check")), QStringLiteral("▲ 시험 복호화 전 · 아직 확인 안 됨"));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-05-backup")).contains(QStringLiteral("만듦 · 시험 복호화 전")); }, kWait));
  find<QPushButton>(dlg, QStringLiteral("S13-05-backup-test"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg->property("tested").toBool(); }, kWait));
  EXPECT_TRUE(text(dlg, QStringLiteral("S13-05-backup-check")).startsWith(QStringLiteral("✓ 정문 PTZ-01 · ")));
  EXPECT_FALSE(find<QPushButton>(dlg, QStringLiteral("S13-05-backup-test"))->isVisible());  // testPending = false
  const json verify = http_.requests("POST", QStringLiteral("/api/v1/keys/backup/verify")).front().json();
  EXPECT_EQ(verify["name"], "keys-A-20261025T120000.nkb");
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-05-backup")).endsWith(QStringLiteral("시험 복호화 통과")); }, kWait));
  find<QPushButton>(dlg, QStringLiteral("S13-05-backup-close-2"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg.isNull(); }, kWait));
}

TEST_F(StoragePageTest, BackupVerifyMissingOnServerIsPending) {
  verify_status_ = 404;
  auto p = page();
  QPointer<QDialog> dlg = p->askBackup();
  find<QLineEdit>(dlg, QStringLiteral("S13-05-backup-password"))->setText(QStringLiteral("pw"));
  find<QPushButton>(dlg, QStringLiteral("S13-05-backup-make"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg->property("step").toInt() == 2; }, kWait));
  find<QPushButton>(dlg, QStringLiteral("S13-05-backup-test"))->click();
  ASSERT_TRUE(waitUntil([&] { return text(dlg, QStringLiteral("S13-05-backup-check")).startsWith(QStringLiteral("▲ 서버 준비 중")); }, kWait));
  EXPECT_TRUE(find<QPushButton>(dlg, QStringLiteral("S13-05-backup-test"))->isVisible());
  dlg->reject();
}

TEST_F(StoragePageTest, SelftestRunMarksManual) {
  // 핸들러 3(runSelftest) — 재인증 뒤 자가시험 줄이 "수동"
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-04-state-box"); }, kWait));
  find<QPushButton>(p.get(), QStringLiteral("S13-04-run"))->click();
  QDialog* st = p->findChild<QDialog*>(QStringLiteral("S13-04-selftest"));
  ASSERT_NE(st, nullptr);
  find<QLineEdit>(st, QStringLiteral("S13-04-selftest-password"))->setText(QStringLiteral("pw"));
  find<QPushButton>(st, QStringLiteral("S13-04-selftest-ok"))->click();
  ASSERT_TRUE(waitUntil([&] { return !http_.requests("POST", QStringLiteral("/api/v1/system/crypto/selftest")).isEmpty(); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-04-selftest")).endsWith(QStringLiteral("수동 · KAT 15")); }, kWait));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-04-msg")).startsWith(QStringLiteral("✓ 자가시험 끝")));
}

TEST_F(StoragePageTest, CryptoErrorOffersReinitWithReason) {
  crypto_state_ = QStringLiteral("ERROR");
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-04-state-box"); }, kWait));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-04-state")), QStringLiteral("✕ ERROR"));
  EXPECT_TRUE(shown(p.get(), QStringLiteral("S13-04-note")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-04-note")).startsWith(QStringLiteral("✕ 녹화 멈춤 · 평문으로 저장하지 않습니다")));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S13-04-run"))->text(), QStringLiteral("재초기화"));
  auto* dlg = p->askSelftest();
  ASSERT_NE(dlg, nullptr);
  EXPECT_EQ(dlg->objectName(), QStringLiteral("S13-04-reinit"));
  auto* ok = find<QPushButton>(dlg, QStringLiteral("S13-04-reinit-ok"));
  find<QLineEdit>(dlg, QStringLiteral("S13-04-reinit-password"))->setText(QStringLiteral("pw"));
  EXPECT_FALSE(ok->isEnabled());  // 사유가 있어야 한다
  find<QLineEdit>(dlg, QStringLiteral("S13-04-reinit-reason"))->setText(QStringLiteral("KAT 실패 복구"));
  EXPECT_TRUE(ok->isEnabled());
  crypto_state_ = QStringLiteral("APPROVED");
  ok->click();
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-04-state")) == QStringLiteral("● APPROVED"); }, kWait));
  const json body = http_.requests("POST", QStringLiteral("/api/v1/system/crypto/reinit")).front().json();
  EXPECT_EQ(body["reason"], "KAT 실패 복구");
  EXPECT_EQ(body["password"], "pw");
}

TEST_F(StoragePageTest, RetryRemoteTarget) {
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return p->findChild<QPushButton*>(QStringLiteral("S13-03-retry-archive-01")) != nullptr; }, kWait));
  find<QPushButton>(p.get(), QStringLiteral("S13-03-retry-archive-01"))->click();
  ASSERT_TRUE(waitUntil([&] { return !http_.requests("POST", QStringLiteral("/api/v1/storage/event-targets/archive-01/retry")).isEmpty(); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-03-msg")) == QStringLiteral("✓ 다시 보내는 중"); }, kWait));
}

TEST_F(StoragePageTest, MissingEndpointsAreServerPendingPerSection) {
  volumes_status_ = 404;
  targets_status_ = 501;
  keys_status_ = 405;
  shred_status_ = 404;
  StoragePage p({&rest_, nullptr});
  p.show();
  auto* vol = find<ui::kit::ScreenState>(&p, QStringLiteral("S13-01-state"));
  ASSERT_TRUE(waitUntil([&] { return vol->state() == SState::ServerPending; }, kWait));
  ASSERT_TRUE(waitUntil([&] { return find<ui::kit::ScreenState>(&p, QStringLiteral("S13-03-state"))->state() == SState::ServerPending; }, kWait));
  ASSERT_TRUE(waitUntil([&] { return find<ui::kit::ScreenState>(&p, QStringLiteral("S13-05-state"))->state() == SState::ServerPending; }, kWait));
  ASSERT_TRUE(waitUntil([&] { return find<ui::kit::ScreenState>(&p, QStringLiteral("S13-06-state"))->state() == SState::ServerPending; }, kWait));
  EXPECT_EQ(vol->property("screenState").toString(), QStringLiteral("server_pending"));
  // 있는 구역은 그대로 쓴다
  ASSERT_TRUE(waitUntil([&] { return ready(&p, "S13-02-state") && ready(&p, "S13-04-state-box"); }, kWait));
  auto* add = find<QPushButton>(&p, QStringLiteral("S13-01-add"));
  EXPECT_FALSE(add->isEnabled());
  EXPECT_TRUE(add->toolTip().startsWith(QStringLiteral("서버 준비 중")));
  EXPECT_FALSE(find<QPushButton>(&p, QStringLiteral("S13-05-pass"))->isEnabled());
  EXPECT_EQ(p.askChangeKek(), nullptr);
  // 녹화 볼륨 용량을 모르면 예상은 "—"
  EXPECT_EQ(find<QLabel>(&p, QStringLiteral("S13-02-est-a"))->property("estimate").toString(), QStringLiteral("unknown"));
}

TEST_F(StoragePageTest, ForbiddenSectionIsNoPermission) {
  volumes_status_ = 403;
  StoragePage p({&rest_, nullptr});
  p.show();
  auto* vol = find<ui::kit::ScreenState>(&p, QStringLiteral("S13-01-state"));
  ASSERT_TRUE(waitUntil([&] { return vol->state() == SState::NoPermission; }, kWait));
}

TEST_F(StoragePageTest, WithoutPermissionButtonsAreDisabledWithTooltip) {
  net::SessionManager session;
  ASSERT_TRUE(test::loginSession(http_, session, {QStringLiteral("camera.manage")}));
  auto p = page(&session);
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-04-state-box"); }, kWait));
  auto* add = find<QPushButton>(p.get(), QStringLiteral("S13-01-add"));
  EXPECT_TRUE(add->isVisible());  // 숨기지 않는다
  EXPECT_FALSE(add->isEnabled());
  EXPECT_EQ(add->toolTip(), QStringLiteral("권한: storage.manage 필요"));
  EXPECT_EQ(find<QToolButton>(p.get(), QStringLiteral("S13-01-remove-3"))->toolTip(), QStringLiteral("권한: storage.manage 필요"));
  EXPECT_EQ(p->askRemoveVolume(QStringLiteral("3")), nullptr);
  for (const char* name : {"S13-05-pass", "S13-05-backup-run", "S13-04-run"}) {
    auto* b = find<QPushButton>(p.get(), QString::fromLatin1(name));
    EXPECT_TRUE(b->isVisible()) << name;
    EXPECT_FALSE(b->isEnabled()) << name;
    EXPECT_EQ(b->toolTip(), QStringLiteral("권한: system.config 필요")) << name;
  }
  EXPECT_EQ(p->askChangeKek(), nullptr);
  EXPECT_EQ(p->askBackup(), nullptr);
  EXPECT_EQ(p->askSelftest(), nullptr);
}

TEST_F(StoragePageTest, ServerSwitchingLocksChanges) {
  net::SessionManager session;
  ASSERT_TRUE(test::loginSession(http_, session, {QStringLiteral("storage.manage"), QStringLiteral("system.config")}));
  auto p = page(&session);
  ASSERT_TRUE(waitUntil([&] { return find<QPushButton>(p.get(), QStringLiteral("S13-05-pass"))->isEnabled(); }, kWait));
  ASSERT_TRUE(test::startSwitching(http_, session));
  ASSERT_TRUE(waitUntil([&] { return p->switching(); }, kWait));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S13-switching"))->isVisible());
  for (const char* name : {"S13-01-add", "S13-05-pass", "S13-05-backup-run", "S13-04-run"}) {
    auto* b = find<QPushButton>(p.get(), QString::fromLatin1(name));
    EXPECT_FALSE(b->isEnabled()) << name;
    EXPECT_EQ(b->toolTip(), QStringLiteral("서버 전환 중 · 변경 잠김")) << name;
  }
  EXPECT_FALSE(find<QToolButton>(p.get(), QStringLiteral("S13-01-remove-3"))->isEnabled());
  EXPECT_EQ(p->askAddVolume(), nullptr);
  EXPECT_EQ(p->askChangeKek(), nullptr);
  // 다시 붙으면 잠김이 풀리고 새로 읽는다
  ASSERT_TRUE(test::finishSwitching(http_, session));
  ASSERT_TRUE(waitUntil([&] { return !find<QWidget>(p.get(), QStringLiteral("S13-switching"))->isVisible(); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return find<QPushButton>(p.get(), QStringLiteral("S13-01-add"))->isEnabled(); }, kWait));
}

// 서버 자가시험 항목의 ok 는 통과 true · 실패 false · 아직 안 함 null(routes_crypto.cpp). null 이 섞여도 화면이 깨지지 않고 통과한
// 항목만 센다(U-054 K5 R9 — value("ok", false) 는 null 에 type_error 를 던진다).
TEST_F(StoragePageTest, SelftestItemNotRunYetCountsAsNotPassed) {
  selftest_pending_ = true;
  crypto_state_ = QStringLiteral("ERROR");
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-04-state-box"); }, kWait));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-04-selftest")).startsWith(QStringLiteral("✕ 실패 14/15 · ")))
      << text(p.get(), QStringLiteral("S13-04-selftest")).toStdString();
}

// 이 판의 서버는 이벤트 저장 대상으로 보내지 않는다(전송기 E3) — 항목 state 가 늘 inactive(811b · PRD REST 표). 「✕ 연결 안 됨」 ·
// [다시 시도] 가 아니라 회색 「전송 준비 중 · 서버에 전송기 없음」(U-054 K5 덧 · t17s 발견).
TEST_F(StoragePageTest, InactiveEventTargetIsNotAFailure) {
  targets_inactive_ = true;
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-03-state"); }, kWait));
  for (const char* id : {"evt-local-1", "archive-02"}) {
    SCOPED_TRACE(id);
    EXPECT_EQ(text(p.get(), QStringLiteral("S13-03-state-%1").arg(QLatin1String(id))), QStringLiteral("전송 준비 중 · 서버에 전송기 없음"));
    EXPECT_EQ(find<QWidget>(p.get(), QStringLiteral("S13-03-target-%1").arg(QLatin1String(id)))->property("box").toString(), QStringLiteral("plain"));
    EXPECT_EQ(p->findChild<QPushButton*>(QStringLiteral("S13-03-retry-%1").arg(QLatin1String(id))), nullptr);
  }
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-03-name-archive-02")), QStringLiteral("보관 서버"));
}
