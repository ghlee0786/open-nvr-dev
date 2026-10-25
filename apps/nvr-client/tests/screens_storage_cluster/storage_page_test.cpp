// 저장소 · 키(S13) 화면 시험 — 가짜 REST 로 구역 채움(볼륨 · 보존 예측 · 이벤트 저장 대상 · 암호 모듈 · 키) · 볼륨 추가 · 제거(위험 확인 ·
// 마지막 녹화 볼륨 불가) · 카메라 보존 정책 저장(사전/사후 · 대상) · 보존 단축 위험 확인 · 저장 실패 띠 · KEK 회전 위험 확인 · 키 백업 · 자가시험 ·
// 재초기화 · 서버 준비 중 · 권한 없음(비활성 + 툴팁) · 서버 전환 중 잠김을 본다. 기다림은 모두 조건 대기다.
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <gtest/gtest.h>

#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/storage_cluster/storage_page.h"
#include "session_fixture.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/danger_confirm.h"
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
      http_.route(method, "/api/v1/storage/volumes/", [](const auto&) { return Response::json(202, {{"state", "draining"}, {"open_files", 2}}); }, true);
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(
          200, json::array({{{"id", "a"},
                             {"name", "정문 PTZ-01"},
                             {"record_profile", "p1"},
                             {"media_profiles", json::array({{{"token", "p1"}, {"bitrate_kbps", 4096}}})},
                             {"recording", {{"retention_days", 30}, {"pre_event_s", 5}, {"post_event_s", 10}, {"event_storage", "evt-local-1"}}}},
                            {{"id", "b"},
                             {"name", "로비"},
                             {"recording", {{"retention_days", 30}, {"pre_event_s", 5}, {"post_event_s", 10}, {"event_storage", ""}}}}}));
    });
    // 실측 비트레이트 — a 는 8 Mbps(설정 4 Mbps 보다 크다), b 는 4 Mbps
    http_.route("GET", "/api/v1/cameras/", [](const FakeHttpServer::Request& r) {
      const double kbps = r.path.contains(QStringLiteral("/a/")) ? 8000 : 4000;
      return Response::json(200, {{"channels", {{"record", {{"state", "streaming"}, {"stats", {{"bitrate_kbps", kbps}}}}}}}});
    }, true);
    http_.route("PUT", "/api/v1/cameras/", [this](const FakeHttpServer::Request& r) {
      if (put_status_ != 200) return Response::error(put_status_, QStringLiteral("internal"), QStringLiteral("디스크 오류"));
      return Response::json(200, r.json());
    }, true);
    http_.route("GET", "/api/v1/storage/event-targets", [this](const auto&) {
      if (targets_status_ != 200) return Response::error(targets_status_, QStringLiteral("x"), QStringLiteral("x"));
      return Response::json(200, json::array({{{"id", "evt-local-1"}, {"kind", "local"}, {"path", "E:\\events"}, {"state", "ok"}, {"cameras", 2},
                                               {"today_clips", 412}, {"today_bytes", 9.8e9}},
                                              {{"id", "archive-01"}, {"kind", "remote"}, {"url", "https://10.0.0.30:7444"}, {"state", "retrying"},
                                               {"queued", 37}, {"queued_bytes", 1.8e8}, {"buffer_bytes", 2e8}, {"buffer_max_bytes", 2e10}}}));
    });
    http_.route("POST", "/api/v1/storage/event-targets/archive-01/retry", [](const auto&) { return Response::json(200, json::object()); });
    http_.route("GET", "/api/v1/system/crypto", [this](const auto&) {
      json tests = json::array();
      for (int i = 0; i < 15; ++i) tests.push_back({{"name", "kat" + std::to_string(i)}, {"ok", true}});
      return Response::json(200, {{"state", ss(crypto_state_)},
                                  {"module", {{"name", "kcrypto"}, {"version", "1.0.0"}}},
                                  {"last_error", "KAT ARIA 실패"},
                                  {"selftest", {{"at_us", 1'700'000'000'000'000}, {"ok", crypto_state_ == QLatin1String("APPROVED")}, {"tests", tests}}}});
    });
    http_.route("POST", "/api/v1/system/crypto/selftest", [](const auto&) { return Response::json(200, {{"ok", true}}); });
    http_.route("POST", "/api/v1/system/crypto/reinit", [](const auto&) { return Response::json(200, {{"state", "APPROVED"}, {"recording_resumed", true}}); });
    http_.route("GET", "/api/v1/keys", [this](const auto&) {
      if (keys_status_ != 200) return Response::error(keys_status_, QStringLiteral("x"), QStringLiteral("x"));
      return Response::json(200, {{"kwk_provider", "dpapi-machine"},
                                  {"kek", json::array({{{"id", "kek-2026-10"}, {"state", "active"}, {"created_us", 1'700'000'000'000'000}, {"escrowed_us", 0}}})},
                                  {"dek", {{"active", 1440}, {"shredded", 48}}},
                                  {"backups", json::array()}});
    });
    http_.route("PUT", "/api/v1/keys/kek", [](const auto&) {
      return Response::json(200, {{"job", "j1"}, {"state", "escrow_required"}, {"done_rows", 1440}, {"total_rows", 1440}});
    });
    http_.route("POST", "/api/v1/keys/backup", [](const auto&) {
      return Response::json(200, {{"name", "keys-A-20261025T120000.nkb"}, {"created_us", 1}, {"expires_us", 1'761'000'000'000'000}});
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
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static bool ready(QWidget* root, const char* name) {
    auto* s = root->findChild<ui::kit::ScreenState*>(QString::fromLatin1(name));
    return s && s->state() == SState::Ready;
  }
  static QString text(QWidget* root, const QString& name) { return find<QLabel>(root, name)->text(); }
  static QString saveState(QWidget* root) { return find<QLabel>(root, QStringLiteral("S13-status"))->property("saveState").toString(); }

  FakeHttpServer http_;
  net::RestClient rest_;
  json volumes_;
  int volumes_status_ = 200, add_status_ = 200, put_status_ = 200, targets_status_ = 200, keys_status_ = 200;
  QString crypto_state_ = QStringLiteral("APPROVED");
};

}  // namespace

TEST_F(StoragePageTest, LoadsAllSections) {
  auto p = page();
  EXPECT_EQ(p->objectName(), QStringLiteral("S13"));
  ASSERT_EQ(p->volumes().size(), 3);
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-01-used-1")).startsWith(QStringLiteral("60% · 2.40 TB / 4.00 TB")));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-01-state-1")), QStringLiteral("✓ 정상"));
  // 실측 8 Mbps + 4 Mbps × 30일 = 3.89 TB > 녹화 볼륨 3.8 TB(95%) → 부족
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-02-avg-a")) == QStringLiteral("8.0 Mbps"); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-02-avg-b")) == QStringLiteral("4.0 Mbps"); }, kWait));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S13-02-est-a"))->property("estimate").toString(), QStringLiteral("short"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S13-02-total"))->property("shortfall").toBool());
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-02-total")).contains(QStringLiteral("보유 3.80 TB")));
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-03-state"); }, kWait));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-03-state-evt-local-1")).startsWith(QStringLiteral("✓ 정상 · 2대 · 오늘 412개")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-03-state-archive-01")).contains(QStringLiteral("▲ 재시도 중 · 대기 37개 180 MB")));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-03-state-archive-01")).contains(QStringLiteral("버퍼 200 MB / 20.0 GB")));
  EXPECT_NE(p->findChild<QPushButton*>(QStringLiteral("S13-03-retry-archive-01")), nullptr);
  EXPECT_EQ(p->findChild<QPushButton*>(QStringLiteral("S13-03-retry-evt-local-1")), nullptr);  // 로컬 · 정상은 다시 시도 없음
  // 대상 목록이 오면 카메라별 대상 고르기에 들어간다
  ASSERT_TRUE(waitUntil([&] { return find<QComboBox>(p.get(), QStringLiteral("S13-02-target-a"))->findData(QStringLiteral("archive-01")) >= 0; }, kWait));
  EXPECT_EQ(find<QComboBox>(p.get(), QStringLiteral("S13-02-target-a"))->currentData().toString(), QStringLiteral("evt-local-1"));
  EXPECT_EQ(find<QSpinBox>(p.get(), QStringLiteral("S13-02-pre-a"))->value(), 5);
  EXPECT_EQ(find<QSpinBox>(p.get(), QStringLiteral("S13-02-post-a"))->value(), 10);
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-04-state-box"); }, kWait));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-04-state")), QStringLiteral("● APPROVED"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-04-selftest")).startsWith(QStringLiteral("✓ 통과 15/15")));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S13-04-run"))->text(), QStringLiteral("자가시험 실행"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-05-kek")), QStringLiteral("kek-2026-10"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-05-list")).contains(QStringLiteral("▲ 에스크로 없음")));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-05-dek")), QStringLiteral("1440개 사용 · 파기 48"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-05-backup")).startsWith(QStringLiteral("▲ 백업 없음")));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S13-05-noexport"))->isVisible());
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
}

TEST_F(StoragePageTest, LastRecordVolumeCannotBeRemoved) {
  auto p = page();
  auto* last = find<QPushButton>(p.get(), QStringLiteral("S13-01-remove-1"));
  EXPECT_FALSE(last->isEnabled());
  EXPECT_EQ(last->toolTip(), QStringLiteral("마지막 녹화 볼륨은 제거할 수 없습니다"));
  EXPECT_EQ(p->askRemoveVolume(QStringLiteral("1")), nullptr);
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S13-01-remove-3"))->isEnabled());
}

TEST_F(StoragePageTest, RemoveVolumeNeedsReasonAndPath) {
  auto p = page();
  auto* dlg = qobject_cast<ui::kit::DangerConfirm*>(p->askRemoveVolume(QStringLiteral("3")));
  ASSERT_NE(dlg, nullptr);
  EXPECT_EQ(dlg->objectName(), QStringLiteral("S13-01-remove"));
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->reasonEdit()->setText(QStringLiteral("디스크 교체"));
  dlg->nameEdit()->setText(QStringLiteral("F:\\spar"));
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->nameEdit()->setText(QStringLiteral("F:\\spare"));
  EXPECT_TRUE(dlg->executeButton()->isEnabled());
  EXPECT_TRUE(find<QRadioButton>(dlg, QStringLiteral("S13-01-mode-drain"))->isChecked());
  find<QRadioButton>(dlg, QStringLiteral("S13-01-mode-detach"))->setChecked(true);
  dlg->executeButton()->click();
  ASSERT_TRUE(waitUntil([&] { return !http_.requests("DELETE", QStringLiteral("/api/v1/storage/volumes/3")).isEmpty(); }, kWait));
  EXPECT_EQ(http_.requests("DELETE", QStringLiteral("/api/v1/storage/volumes/3")).front().json()["reason"], "디스크 교체");
  ASSERT_TRUE(waitUntil([&] { return find<QLabel>(p.get(), QStringLiteral("S13-01-msg"))->isVisible(); }, kWait));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-01-msg")).startsWith(QStringLiteral("✓ 목록에서 뺐습니다")));

  // 기본 방식 = 쓰기만 멈춤(drain)
  auto* d2 = qobject_cast<ui::kit::DangerConfirm*>(p->askRemoveVolume(QStringLiteral("2")));
  ASSERT_NE(d2, nullptr);
  d2->reasonEdit()->setText(QStringLiteral("점검"));
  d2->nameEdit()->setText(QStringLiteral("E:\\events"));
  d2->executeButton()->click();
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
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S13-01-remove-1"))->isEnabled());
}

TEST_F(StoragePageTest, AddVolumeFailureKeepsDialog) {
  add_status_ = 409;
  auto p = page();
  QPointer<QDialog> dlg = p->askAddVolume();
  ASSERT_TRUE(dlg);
  find<QLineEdit>(dlg, QStringLiteral("S13-01-add-path"))->setText(QStringLiteral("Z:\\x"));
  find<QPushButton>(dlg, QStringLiteral("S13-01-add-ok"))->click();
  ASSERT_TRUE(waitUntil([&] { return dlg && find<QLabel>(dlg, QStringLiteral("S13-01-add-error"))->isVisible(); }, kWait));
  EXPECT_TRUE(find<QLabel>(dlg, QStringLiteral("S13-01-add-error"))->text().contains(QStringLiteral("경로에 쓸 수 없다")));
  EXPECT_TRUE(dlg->isVisible());
  dlg->reject();
}

TEST_F(StoragePageTest, PolicyEditSavesPrePostAndTarget) {
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-03-state"); }, kWait));
  find<QSpinBox>(p.get(), QStringLiteral("S13-02-pre-b"))->setValue(3);
  find<QSpinBox>(p.get(), QStringLiteral("S13-02-post-b"))->setValue(20);
  StoragePage::Policy pol = p->policy(QStringLiteral("b"));
  pol.event_storage = QStringLiteral("archive-01");
  p->setPolicy(QStringLiteral("b"), pol);
  EXPECT_EQ(p->dirtyCount(), 1);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("dirty"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S13-status"))->text(), QStringLiteral("● 저장 안 됨 · 1대"));
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S13-save"))->isEnabled());
  // 보존 단축이 없으면 확인 창 없이 저장한다
  EXPECT_EQ(p->askSave(), nullptr);
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QStringLiteral("saved"); }, kWait));
  const auto puts = http_.requests("PUT", QStringLiteral("/api/v1/cameras/b/recording"));
  ASSERT_EQ(puts.size(), 1);
  const json body = puts.front().json();
  EXPECT_EQ(body["pre_event_s"], 3);
  EXPECT_EQ(body["post_event_s"], 20);
  EXPECT_EQ(body["event_storage"], "archive-01");
  EXPECT_EQ(body["retention_days"], 30);
  EXPECT_FALSE(body.contains("reason"));
  EXPECT_TRUE(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a/recording")).isEmpty());  // 바뀐 카메라만
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S13-notice"))->isVisible());
  EXPECT_EQ(p->dirtyCount(), 0);
}

TEST_F(StoragePageTest, RetentionCutIsDangerous) {
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-02-avg-a")) == QStringLiteral("8.0 Mbps"); }, kWait));
  find<QSpinBox>(p.get(), QStringLiteral("S13-02-days-b"))->setValue(7);
  // 7일로 줄이면 필요량이 용량 안에 든다 — 예상이 바로 바뀐다
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S13-02-est-a"))->property("estimate").toString(), QStringLiteral("ok"));
  EXPECT_FALSE(find<QLabel>(p.get(), QStringLiteral("S13-02-total"))->property("shortfall").toBool());
  auto* dlg = qobject_cast<ui::kit::DangerConfirm*>(p->askSave());
  ASSERT_NE(dlg, nullptr);
  EXPECT_EQ(dlg->objectName(), QStringLiteral("S13-02-danger"));
  EXPECT_TRUE(find<QLabel>(dlg, QStringLiteral("dangerImpact"))->text().contains(QStringLiteral("로비 : 30일 → 7일")));
  dlg->reasonEdit()->setText(QStringLiteral("용량 부족"));
  dlg->nameEdit()->setText(QStringLiteral("보존 단축"));
  dlg->executeButton()->click();
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QStringLiteral("saved"); }, kWait));
  const json body = http_.requests("PUT", QStringLiteral("/api/v1/cameras/b/recording")).front().json();
  EXPECT_EQ(body["retention_days"], 7);
  EXPECT_EQ(body["reason"], "용량 부족");
}

TEST_F(StoragePageTest, SaveFailureKeepsChangesUntilRetryOrDiscard) {
  put_status_ = 500;
  auto p = page();
  find<QSpinBox>(p.get(), QStringLiteral("S13-02-pre-a"))->setValue(8);
  EXPECT_EQ(p->askSave(), nullptr);
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QStringLiteral("failed"); }, kWait));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S13-failed"))->isVisible());
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-failed-text")), QStringLiteral("디스크 오류 · 변경 1대 유지"));
  EXPECT_EQ(p->dirtyCount(), 1);
  EXPECT_EQ(find<QSpinBox>(p.get(), QStringLiteral("S13-02-pre-a"))->value(), 8);
  // 다시 저장 → 성공
  put_status_ = 200;
  find<QPushButton>(p.get(), QStringLiteral("S13-failed-retry"))->click();
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QStringLiteral("saved"); }, kWait));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S13-failed"))->isVisible());
  // 버리기 = 서버 값으로
  put_status_ = 500;
  find<QSpinBox>(p.get(), QStringLiteral("S13-02-post-a"))->setValue(30);
  p->askSave();
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QStringLiteral("failed"); }, kWait));
  find<QPushButton>(p.get(), QStringLiteral("S13-failed-discard"))->click();
  EXPECT_EQ(p->dirtyCount(), 0);
  EXPECT_EQ(find<QSpinBox>(p.get(), QStringLiteral("S13-02-post-a"))->value(), 10);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
}

TEST_F(StoragePageTest, KekRotationIsDangerousAndShowsEscrowRequired) {
  auto p = page();
  auto* dlg = qobject_cast<ui::kit::DangerConfirm*>(p->askRotateKek());
  ASSERT_NE(dlg, nullptr);
  EXPECT_TRUE(find<QLabel>(dlg, QStringLiteral("dangerImpact"))->text().contains(QStringLiteral("DEK 1440개")));
  dlg->reasonEdit()->setText(QStringLiteral("정기 교체"));
  dlg->nameEdit()->setText(QStringLiteral("kek-2026-10"));
  EXPECT_FALSE(dlg->executeButton()->isEnabled());  // 비밀번호(재인증)도 있어야 한다
  find<QLineEdit>(dlg, QStringLiteral("S13-05-rotate-password"))->setText(QStringLiteral("pw"));
  EXPECT_TRUE(dlg->executeButton()->isEnabled());
  dlg->reasonEdit()->clear();
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->reasonEdit()->setText(QStringLiteral("정기 교체"));
  dlg->executeButton()->click();
  ASSERT_TRUE(waitUntil([&] { return find<QLabel>(p.get(), QStringLiteral("S13-05-job"))->isVisible(); }, kWait));
  const json body = http_.requests("PUT", QStringLiteral("/api/v1/keys/kek")).front().json();
  EXPECT_EQ(body["password"], "pw");
  EXPECT_EQ(body["reason"], "정기 교체");
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S13-05-job"))->property("jobState").toString(), QStringLiteral("escrow_required"));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-05-job")).startsWith(QStringLiteral("▲ 다시 감싸기 끝 · 에스크로 필요")));
}

TEST_F(StoragePageTest, KeyBackupAndSelftest) {
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-04-state-box"); }, kWait));
  auto* backup = p->askBackup();
  ASSERT_NE(backup, nullptr);
  auto* ok = find<QPushButton>(backup, QStringLiteral("S13-05-backup-dialog-ok"));
  EXPECT_FALSE(ok->isEnabled());
  find<QLineEdit>(backup, QStringLiteral("S13-05-backup-dialog-password"))->setText(QStringLiteral("pw"));
  ok->click();
  ASSERT_TRUE(waitUntil([&] { return find<QLabel>(p.get(), QStringLiteral("S13-05-msg"))->isVisible(); }, kWait));
  EXPECT_TRUE(text(p.get(), QStringLiteral("S13-05-msg")).startsWith(QStringLiteral("✓ 백업 만듦 · keys-A-20261025T120000.nkb")));
  EXPECT_EQ(http_.requests("POST", QStringLiteral("/api/v1/keys/backup")).front().json()["password"], "pw");

  auto* st = p->askSelftest();
  ASSERT_NE(st, nullptr);
  EXPECT_EQ(st->objectName(), QStringLiteral("S13-04-selftest"));
  find<QLineEdit>(st, QStringLiteral("S13-04-selftest-password"))->setText(QStringLiteral("pw"));
  find<QPushButton>(st, QStringLiteral("S13-04-selftest-ok"))->click();
  ASSERT_TRUE(waitUntil([&] { return !http_.requests("POST", QStringLiteral("/api/v1/system/crypto/selftest")).isEmpty(); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), QStringLiteral("S13-04-msg")).startsWith(QStringLiteral("✓ 자가시험 끝")); }, kWait));
}

TEST_F(StoragePageTest, CryptoErrorOffersReinitWithReason) {
  crypto_state_ = QStringLiteral("ERROR");
  auto p = page();
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-04-state-box"); }, kWait));
  EXPECT_EQ(text(p.get(), QStringLiteral("S13-04-state")), QStringLiteral("✕ ERROR"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S13-04-note"))->isVisible());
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
  StoragePage p({&rest_, nullptr});
  p.show();
  auto* vol = find<ui::kit::ScreenState>(&p, QStringLiteral("S13-01-state"));
  ASSERT_TRUE(waitUntil([&] { return vol->state() == SState::ServerPending; }, kWait));
  ASSERT_TRUE(waitUntil([&] { return find<ui::kit::ScreenState>(&p, QStringLiteral("S13-03-state"))->state() == SState::ServerPending; }, kWait));
  ASSERT_TRUE(waitUntil([&] { return find<ui::kit::ScreenState>(&p, QStringLiteral("S13-05-state"))->state() == SState::ServerPending; }, kWait));
  EXPECT_EQ(vol->property("screenState").toString(), QStringLiteral("server_pending"));
  // 있는 구역은 그대로 쓴다
  ASSERT_TRUE(waitUntil([&] { return ready(&p, "S13-02-state") && ready(&p, "S13-04-state-box"); }, kWait));
  auto* add = find<QPushButton>(&p, QStringLiteral("S13-01-add"));
  EXPECT_FALSE(add->isEnabled());
  EXPECT_TRUE(add->toolTip().startsWith(QStringLiteral("서버 준비 중")));
  EXPECT_FALSE(find<QPushButton>(&p, QStringLiteral("S13-05-rotate"))->isEnabled());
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
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S13-01-remove-3"))->toolTip(), QStringLiteral("권한: storage.manage 필요"));
  EXPECT_EQ(p->askRemoveVolume(QStringLiteral("3")), nullptr);
  auto* rotate = find<QPushButton>(p.get(), QStringLiteral("S13-05-rotate"));
  EXPECT_FALSE(rotate->isEnabled());
  EXPECT_EQ(rotate->toolTip(), QStringLiteral("권한: system.config 필요"));
  EXPECT_EQ(p->askRotateKek(), nullptr);
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S13-04-run"))->isEnabled());
  // 보존 정책은 camera.manage 가 있으므로 고칠 수 있다
  EXPECT_TRUE(find<QSpinBox>(p.get(), QStringLiteral("S13-02-days-a"))->isEnabled());
}

TEST_F(StoragePageTest, WithoutCameraManagePolicyIsReadOnly) {
  net::SessionManager session;
  ASSERT_TRUE(test::loginSession(http_, session, {QStringLiteral("storage.manage")}));
  auto p = page(&session);
  auto* days = find<QSpinBox>(p.get(), QStringLiteral("S13-02-days-a"));
  EXPECT_FALSE(days->isEnabled());
  EXPECT_EQ(days->toolTip(), QStringLiteral("권한: camera.manage 필요"));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("readonly"));
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S13-01-add"))->isEnabled());
}

TEST_F(StoragePageTest, ServerSwitchingLocksChangesAndKeepsDraft) {
  net::SessionManager session;
  ASSERT_TRUE(test::loginSession(http_, session,
                                 {QStringLiteral("storage.manage"), QStringLiteral("camera.manage"), QStringLiteral("system.config")}));
  auto p = page(&session);
  find<QSpinBox>(p.get(), QStringLiteral("S13-02-post-a"))->setValue(15);
  ASSERT_EQ(p->dirtyCount(), 1);
  ASSERT_TRUE(test::startSwitching(http_, session));
  ASSERT_TRUE(waitUntil([&] { return p->switching(); }, kWait));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S13-switching"))->isVisible());
  EXPECT_EQ(saveState(p.get()), QStringLiteral("locked"));
  auto* save = find<QPushButton>(p.get(), QStringLiteral("S13-save"));
  EXPECT_FALSE(save->isEnabled());
  EXPECT_EQ(save->toolTip(), QStringLiteral("서버 전환 중 · 변경 잠김"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S13-01-add"))->isEnabled());
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S13-05-rotate"))->isEnabled());
  EXPECT_EQ(p->askSave(), nullptr);
  EXPECT_EQ(p->askAddVolume(), nullptr);
  // 다시 붙으면 잠김이 풀리고 편집은 그대로 남는다
  ASSERT_TRUE(test::finishSwitching(http_, session));
  ASSERT_TRUE(waitUntil([&] { return !find<QWidget>(p.get(), QStringLiteral("S13-switching"))->isVisible(); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return ready(p.get(), "S13-02-state") && saveState(p.get()) == QStringLiteral("dirty"); }, kWait));
  EXPECT_EQ(p->dirtyCount(), 1);
  EXPECT_EQ(find<QSpinBox>(p.get(), QStringLiteral("S13-02-post-a"))->value(), 15);
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S13-save"))->isEnabled());
}
