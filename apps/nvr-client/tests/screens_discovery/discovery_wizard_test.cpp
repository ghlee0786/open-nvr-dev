// 카메라 추가 마법사(S8 → S9) 시험 — 가짜 REST 로 요소 ID · 자동 검색(폴링 · 등록됨 숨기기) · 서버 준비 중 · 권한 없음 ·
// 직접 입력(응답 없음) · IP 범위 · 기능 조사(인증 실패 → 다시 조사) · 프로파일 고르기 · 권고 · 등록 본문 · 배치만 ·
// 다음 단계 의도 · 설치(설정 페이지 · camera.add · Ctrl+Shift+D)를 본다.
#include <QAbstractButton>
#include <QAction>
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QDateTime>
#include <QSignalSpy>
#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QFrame>
#include <QPlainTextEdit>
#include <QStandardItemModel>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/discovery/discovery_wizard.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "screens/discovery/discovery_widgets.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::discovery;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

json steps(const char* device_status, const char* device_error = nullptr) {
  json s = json::array();
  for (int i = 0; i < kStepCount; ++i) {
    json st = {{"step", i + 1}, {"status", i == 1 ? device_status : "ok"}};
    if (i == 1 && device_error) st["error"] = device_error;
    s.push_back(st);
  }
  return s;
}

// 서버가 자격 증명 거절로 조사를 멈춘 결과(probe.cpp stepDevice — 401 · 403 · 인증 Fault 모두 auth_failed, R5.2 조사 인증 상한).
// device_error 는 서버 SoapClient 오류 글 그대로("HTTP <코드>[ <subcode> <reason>]").
json serverAuthRejected(const char* device_error) {
  json s = json::array({{{"step", 1}, {"status", "ok"}}, {{"step", 2}, {"status", "failed"}, {"error", device_error}}});
  for (int i = 2; i < kStepCount; ++i)
    s.push_back({{"step", i + 1},
                 {"status", "failed"},
                 {"error", "auth_failed: 카메라가 자격 증명을 거절해 조사를 멈췄다(계정 잠금 방지)"}});
  return {{"probe_state", "failed"}, {"auth_failed", true}, {"time_offset_ms", 0}, {"steps", s}};
}

json probeFor(const std::string& user) {
  if (user != "admin") return {{"probe_state", "failed"}, {"steps", steps("failed", "HTTP 401")}};
  return {{"vendor", "Hanbit Optics"},
          {"model", "HB-N2310"},
          {"onvif_profiles", {"S", "T"}},
          {"media_profiles",
           {{{"token", "main"}, {"codec", "h264"}, {"width", 1920}, {"height", 1080}, {"fps", 10}, {"gov", 40}},
            {{"token", "sub"}, {"codec", "h264"}, {"width", 640}, {"height", 360}, {"fps", 10}, {"gov", 10}}}},
          {"record_profile", "main"},
          {"live_profile", "sub"},
          {"time_offset_ms", 0},
          {"probe_state", "ok"},
          {"steps", steps("ok")}};
}

class DiscoveryWizardTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "c1"}, {"name", "로비"}, {"host", "10.0.0.7"}, {"http_port", 80}}}));
    });
    http_.route("POST", "/api/v1/discovery/scan",
                [](const auto&) { return Response::json(202, {{"scan_id", "s1"}, {"state", "running"}}); });
    http_.route("GET", "/api/v1/discovery/s1", [this](const auto&) {
      if (++polls_ < 2) return Response::json(200, {{"scan_id", "s1"}, {"state", "running"}, {"devices", json::array()}});
      return Response::json(
          200, {{"scan_id", "s1"},
                {"state", "done"},
                {"devices",
                 {{{"ip", "10.0.0.5"}, {"endpoint_ref", "urn:uuid:5"}, {"xaddrs", {"http://10.0.0.5/onvif/device_service"}},
                   {"scopes", {"onvif://www.onvif.org/name/Gate"}}, {"profiles", {"S", "T"}}, {"camera_id", ""}},
                  {{"ip", "10.0.0.6"}, {"xaddrs", {"http://10.0.0.6/onvif/device_service"}}, {"camera_id", ""}},
                  {{"ip", "10.0.0.7"}, {"xaddrs", {"http://10.0.0.7/onvif/device_service"}}, {"camera_id", ""}}}}});
    });
    http_.route("POST", "/api/v1/discovery/probe", [this](const FakeHttpServer::Request& r) {
      const json in = r.json();
      if (in.value("host", "") == "10.0.60.9") return Response::error(500, "internal", "연결 실패");
      if (!reject_.empty() && in.value("onvif_url", "").find("10.0.0.6") != std::string::npos)
        return Response::json(200, serverAuthRejected(reject_.c_str()));
      // 10.0.0.6 은 처음엔 다른 계정이라 401
      const std::string url = in.value("onvif_url", "");
      std::string user = in.value("username", "");
      if (url.find("10.0.0.6") != std::string::npos && in.value("password", "") != "right") user = "wrong";
      return Response::json(200, probeFor(user));
    });
    http_.route("POST", "/api/v1/cameras", [this](const FakeHttpServer::Request& r) {
      return Response::json(201, {{"id", "new-" + std::to_string(++created_)}, {"name", r.json().value("name", "")}});
    });
    rest_.setBaseUrl(http_.url());
    DiscoveryWizard::Deps deps;
    deps.rest = &rest_;
    deps.poll_ms = 10;
    wiz_ = std::make_unique<DiscoveryWizard>(deps);
    wiz_->resize(1440, 860);
  }

  template <class T = QWidget>
  T* find(const QString& name) const {
    return wiz_->findChild<T*>(name);
  }
  QString phase() const { return find("S8-02-status")->property("scanPhase").toString(); }
  SState state(const char* id) const { return find<ui::kit::ScreenState>(QString::fromLatin1(id))->state(); }

  void scanAndWait() {
    wiz_->startSearch();
    ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("done") || phase() == QLatin1String("idle"); }));
  }
  bool probing() const {
    for (const auto& t : wiz_->targets())
      if (t.running) return true;
    return false;
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  int polls_ = 0;
  int created_ = 0;
  std::string reject_;  // 비어 있지 않으면 10.0.0.6 조사는 서버가 이 오류 글로 auth_failed 를 돌려준다
  std::unique_ptr<DiscoveryWizard> wiz_;
};

}  // namespace

// 화면 요소는 와이어프레임 요소 ID 로 찾을 수 있고, 서버에 없는 것은 서버 준비 중으로 보인다.
TEST_F(DiscoveryWizardTest, ElementIds) {
  for (const char* id : {"S8", "S8-01", "S8-02", "S8-02-auto", "S8-02-range", "S8-02-manual", "S8-02-scan", "S8-02-status",
                         "S8-03", "S8-04", "S8-04-state", "S8-04-hide", "S8-04-all", "S8-06", "S8-06-user", "S8-06-password",
                         "S8-06-basic", "S8-next", "S8-cancel", "S8-close", "S9", "S9-01", "S9-01-reprobe", "S9-02", "S9-03",
                         "S9-03-table", "S9-03-third", "S9-03-third-none", "S9-04", "S9-04-gop", "S9-04-time", "S9-05", "S9-06",
                         "S9-back", "S9-next", "S8-04-empty", "S8-04-empty-icon", "S8-03-net", "S8-03-net-switch",
                         "S9-01-state", "S9-01-basic", "S9-01-cancel", "S9-04-gop-apply", "S9-04-time-apply"})
    EXPECT_NE(find(QString::fromLatin1(id)), nullptr) << id;
  // 이 가짜 서버에는 NIC 목록이 없다(404) — 검색 위치는 서버 준비 중(서버 기본 경로)
  ASSERT_TRUE(waitFor([&] { return !http_.requests("GET", "/api/v1/system/nics").isEmpty(); }));
  EXPECT_EQ(find("S8-03")->property("screenState").toString(), QStringLiteral("server_pending"));
  EXPECT_FALSE(find("S8-03")->isEnabled());
  // 등록됨 숨기기 · 전체 선택은 표 행 체크와 같은 모양(직접 그린 체크 상자)
  EXPECT_NE(qobject_cast<CheckBox*>(find("S8-04-hide")), nullptr);
  EXPECT_NE(qobject_cast<CheckBox*>(find("S8-04-all")), nullptr);
  EXPECT_EQ(wiz_->step(), DiscoveryWizard::Step::Search);
  EXPECT_EQ(find("S8-04-state")->property("screenState").toString(), QStringLiteral("empty"));
  EXPECT_FALSE(find("S8-next")->isEnabled());
  EXPECT_EQ(find("S8-next")->toolTip(), QStringLiteral("카메라를 하나 이상 고르세요"));
}

// 자동 검색: scan → 폴링 → 결과 표. 등록된 카메라(host · 포트 일치)는 기본으로 숨긴다.
TEST_F(DiscoveryWizardTest, AutoScanPollsAndHidesRegistered) {
  scanAndWait();
  EXPECT_EQ(phase(), QStringLiteral("done"));
  EXPECT_GE(polls_, 2);
  EXPECT_EQ(http_.requests("POST", "/api/v1/discovery/scan")[0].json()["timeout_ms"], kScanTimeoutMs);
  EXPECT_EQ(wiz_->found().size(), 3u);
  EXPECT_EQ(wiz_->results()->rowCount(), 2);
  EXPECT_EQ(find<QLabel>("S8-04-count")->text(), QStringLiteral("2 표시 · 등록됨 숨김"));
  EXPECT_EQ(find<QLabel>("S8-02-status-word")->text(), QStringLiteral("완료"));
  EXPECT_EQ(find<QLabel>("S8-02-status-icon")->property("iconName").toString(), QStringLiteral("check-circle-fill"));
  EXPECT_EQ(state("S8-04-state"), SState::Ready);
  EXPECT_TRUE(find<QLabel>("S8-02-status")->text().contains(QStringLiteral("신규 2 · 등록됨 1")));
  find<QCheckBox>("S8-04-hide")->setChecked(false);
  ASSERT_EQ(wiz_->results()->rowCount(), 3);
  EXPECT_EQ(wiz_->results()->item(2, 7)->text(), QStringLiteral("등록됨 · 로비"));
  EXPECT_FALSE(wiz_->results()->item(2, 0)->isCheckable());

  // 표의 체크 → 선택 · [다음] 글자
  wiz_->results()->item(0, 0)->setCheckState(Qt::Checked);
  EXPECT_EQ(wiz_->selectedKeys(), QStringList{QStringLiteral("urn:uuid:5")});
  EXPECT_TRUE(wiz_->results()->item(0, 0)->data(kRowSelRole).toBool());  // 고른 행 바탕 sel
  EXPECT_EQ(find<QAbstractButton>("S8-next")->text(), QStringLiteral("다음: 기능 조사 · 1대"));
  find<QCheckBox>("S8-04-all")->click();
  EXPECT_EQ(wiz_->selectedKeys().size(), 2);  // 등록된 것은 고르지 않는다
  EXPECT_EQ(wiz_->results()->item(1, 0)->checkState(), Qt::Checked);
  wiz_->setSelected(QStringLiteral("urn:uuid:5"), false);  // 코드로 바꿔도 표 체크가 따라간다
  EXPECT_EQ(wiz_->results()->item(0, 0)->checkState(), Qt::Unchecked);
  EXPECT_FALSE(find<QCheckBox>("S8-04-all")->isChecked());
}

// 검색 엔드포인트가 없으면 서버 준비 중, 권한이 없으면 권한 없음.
TEST_F(DiscoveryWizardTest, ScanServerPendingAndNoPermission) {
  http_.route("POST", "/api/v1/discovery/scan", [](const auto&) { return Response::error(404, "not_found", "없음"); });
  scanAndWait();
  EXPECT_EQ(state("S8-04-state"), SState::ServerPending);
  http_.route("POST", "/api/v1/discovery/scan", [](const auto&) { return Response::error(403, "forbidden", "권한"); });
  scanAndWait();
  EXPECT_EQ(state("S8-04-state"), SState::NoPermission);
}

// 응답한 카메라가 없으면 빈 상태 + [IP 범위로 검색].
TEST_F(DiscoveryWizardTest, EmptyScanOffersRange) {
  http_.route("GET", "/api/v1/discovery/s1",
              [](const auto&) { return Response::json(200, {{"state", "done"}, {"devices", json::array()}}); });
  scanAndWait();
  EXPECT_EQ(find("S8-04-state")->property("screenState").toString(), QStringLiteral("empty"));
  EXPECT_TRUE(find("S8-04-empty")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find<QLabel>("S8-04-empty-title")->text(), QStringLiteral("응답한 카메라가 없습니다"));
  EXPECT_EQ(find<QLabel>("S8-02-status-word")->text(), QStringLiteral("응답 0"));
  // [IP 범위로 검색] → 방식 바꿈(DCLogic toRange) · [직접 입력] → toManual
  auto* primary = find<QAbstractButton>("S8-04-empty-primary");
  EXPECT_EQ(primary->text(), QStringLiteral("IP 범위로 검색"));
  EXPECT_EQ(find<QAbstractButton>("S8-04-empty-secondary")->text(), QStringLiteral("직접 입력"));
  primary->click();
  EXPECT_EQ(wiz_->mode(), DiscoveryWizard::Mode::Range);
  EXPECT_TRUE(find("S8-02-from")->isVisibleTo(wiz_.get()));
  // DCLogic toRange: view = 'result' — 빈 카드가 사라지고 빈 결과 표 · 결과 머리가 보인다
  EXPECT_FALSE(find("S8-04-empty")->isVisibleTo(wiz_.get()));
  EXPECT_TRUE(find("S8-04")->isVisibleTo(wiz_.get()));
  EXPECT_TRUE(find("S8-04-head")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find("S8-04-state")->property("screenState").toString(), QStringLiteral("ready"));
  EXPECT_EQ(find<QLabel>("S8-04-count")->text(), QStringLiteral("0 표시"));
  // 다시 빈 상태로(검색 0대) → [직접 입력] — toManual 도 결과 보기로
  wiz_->setMode(DiscoveryWizard::Mode::Auto);
  scanAndWait();
  ASSERT_TRUE(find("S8-04-empty")->isVisibleTo(wiz_.get()));
  find<QAbstractButton>("S8-04-empty-secondary")->click();
  EXPECT_EQ(wiz_->mode(), DiscoveryWizard::Mode::Manual);
  EXPECT_TRUE(find("S8-02-host")->isVisibleTo(wiz_.get()));
  EXPECT_FALSE(find("S8-04-empty")->isVisibleTo(wiz_.get()));
  EXPECT_TRUE(find("S8-04")->isVisibleTo(wiz_.get()));
}

// 등록된 카메라만 응답했으면 빈 상태의 [등록됨 보이기] 가 숨기기를 끈다.
TEST_F(DiscoveryWizardTest, EmptyWhenOnlyRegisteredShowsThem) {
  http_.route("GET", "/api/v1/discovery/s1", [](const auto&) {
    return Response::json(
        200, {{"state", "done"},
              {"devices", json::array({{{"ip", "10.0.0.7"}, {"xaddrs", json::array({"http://10.0.0.7/onvif/device_service"})}}})}});
  });
  scanAndWait();
  EXPECT_EQ(find<QLabel>("S8-04-empty-title")->text(), QStringLiteral("새 카메라가 없습니다"));
  find<QAbstractButton>("S8-04-empty-primary")->click();
  EXPECT_FALSE(find<QCheckBox>("S8-04-hide")->isChecked());
  EXPECT_EQ(wiz_->results()->rowCount(), 1);
  EXPECT_EQ(find("S8-04-state")->property("screenState").toString(), QStringLiteral("ready"));
}

// 검색 중: [중지] · 진행 막대 · "수집 중", 중지하면 [다시 검색].
TEST_F(DiscoveryWizardTest, ScanningShowsStopProgressAndStops) {
  http_.route("GET", "/api/v1/discovery/s1",
              [](const auto&) { return Response::json(200, {{"state", "running"}, {"devices", json::array()}}); });
  wiz_->startSearch();
  ASSERT_TRUE(waitFor([&] { return find<QLabel>("S8-02-status")->text().contains(QStringLiteral("/ 3.0초")); }));
  EXPECT_EQ(phase(), QStringLiteral("running"));
  EXPECT_TRUE(find("S8-02-stop")->isVisibleTo(wiz_.get()));
  EXPECT_FALSE(find("S8-02-scan")->isVisibleTo(wiz_.get()));
  EXPECT_TRUE(find("S8-02-progress")->isVisibleTo(wiz_.get()));
  EXPECT_TRUE(find<QLabel>("S8-04-count")->text().startsWith(QStringLiteral("수집 중")));
  EXPECT_TRUE(find("S8-04-wait")->isVisibleTo(wiz_.get()));
  find<QAbstractButton>("S8-02-stop")->click();
  EXPECT_EQ(phase(), QStringLiteral("done"));
  EXPECT_EQ(find<QLabel>("S8-02-status-word")->text(), QStringLiteral("중지"));
  EXPECT_EQ(find<QAbstractButton>("S8-02-scan")->text(), QStringLiteral("다시 검색"));
  EXPECT_FALSE(find("S8-04-wait")->isVisibleTo(wiz_.get()));
}

// Basic 허용 스위치(DCLogic toggleBasic): 꺼짐 · Digest ↔ 허용 · 평문 자격 증명 · 감사 기록, 켜면 등록 본문에 allow_basic_auth.
TEST_F(DiscoveryWizardTest, BasicSwitchWarnsAndRegistersAllowBasic) {
  auto* sw = find<QAbstractButton>("S8-06-basic");
  EXPECT_FALSE(sw->isChecked());
  EXPECT_EQ(find<QLabel>("S8-06-basic-label")->text(), QStringLiteral("꺼짐 · Digest"));
  EXPECT_FALSE(find("S8-06-basic-icon")->isVisibleTo(wiz_.get()));
  sw->click();
  EXPECT_TRUE(sw->isChecked());
  EXPECT_EQ(find<QLabel>("S8-06-basic-label")->text(), QStringLiteral("허용 · 평문 자격 증명 · 감사 기록"));
  EXPECT_EQ(find<QLabel>("S8-06-basic-label")->property("tone").toString(), QStringLiteral("evt"));
  EXPECT_TRUE(find("S8-06-basic-icon")->isVisibleTo(wiz_.get()));

  find<QLineEdit>("S8-06-user")->setText(QStringLiteral("admin"));
  scanAndWait();
  wiz_->setSelected(QStringLiteral("urn:uuid:5"), true);
  wiz_->goProbe();
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  QSignalSpy intents(wiz_.get(), &DiscoveryWizard::intentRequested);
  wiz_->registerAll();
  ASSERT_TRUE(waitFor([&] { return intents.size() == 1; }));
  EXPECT_EQ(http_.requests("POST", "/api/v1/cameras")[0].json()["allow_basic_auth"], true);
  EXPECT_FALSE(sw->isChecked());  // 처음으로 돌아가면 다시 꺼진다
}

// 권한: camera.discover 가 없으면 검색 · 다음이 비활성 + "권한: … 필요", camera.manage 가 없으면 등록이 비활성.
TEST_F(DiscoveryWizardTest, PermissionsDisableWithTooltip) {
  QStringList granted{QStringLiteral("camera.discover")};
  DiscoveryWizard::Deps deps;
  deps.rest = &rest_;
  deps.poll_ms = 10;
  deps.allowed = [&granted](const QString& p) { return granted.contains(p); };
  DiscoveryWizard w(deps);
  auto* scan = w.findChild<QAbstractButton*>(QStringLiteral("S8-02-scan"));
  EXPECT_TRUE(scan->isEnabled());
  w.startSearch();
  ASSERT_TRUE(waitFor([&] {
    return w.findChild<QLabel*>(QStringLiteral("S8-02-status"))->property("scanPhase").toString() == QLatin1String("done");
  }));
  w.setSelected(QStringLiteral("urn:uuid:5"), true);
  w.goProbe();
  ASSERT_TRUE(waitFor([&] { return !w.targets().empty() && !w.targets()[0].running; }));
  auto* next = w.findChild<QAbstractButton*>(QStringLiteral("S9-next"));
  EXPECT_FALSE(next->isEnabled());
  EXPECT_EQ(next->toolTip(), QStringLiteral("권한: camera.manage 필요"));
  granted << QStringLiteral("camera.manage");
  w.refreshPermissions();
  EXPECT_TRUE(next->isEnabled());

  granted.clear();
  w.goSearch();
  w.refreshPermissions();
  EXPECT_FALSE(scan->isEnabled());
  EXPECT_EQ(scan->toolTip(), QStringLiteral("권한: camera.discover 필요"));
  auto* s8next = w.findChild<QAbstractButton*>(QStringLiteral("S8-next"));
  EXPECT_FALSE(s8next->isEnabled());
  EXPECT_EQ(s8next->toolTip(), QStringLiteral("권한: camera.discover 필요"));
}

// 카메라 잠김(HTTP 423): 잠김 줄 · 풀림 예상 시각 · [지금 다시 조사](계정 칸 없음), 상태 칸 "잠김".
TEST_F(DiscoveryWizardTest, LockedCameraShowsUnlockTimeAndRetryNow) {
  http_.route("POST", "/api/v1/discovery/probe", [](const auto&) {
    json s = steps("failed", "HTTP 423 Locked");
    return Response::json(200, {{"probe_state", "failed"}, {"steps", s}, {"locked_until", "2026-10-25T14:58:00"}});
  });
  scanAndWait();
  wiz_->setSelected(QStringLiteral("urn:uuid:5"), true);
  wiz_->goProbe();
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->text(), QStringLiteral("잠김"));
  EXPECT_EQ(find("S9-02")->property("authState").toString(), QStringLiteral("locked"));
  EXPECT_EQ(find<QLabel>("S9-02-title")->text(), QStringLiteral("카메라 잠김"));
  EXPECT_EQ(find<QLabel>("S9-02-chip")->text(), QStringLiteral("풀림 예상 14:58"));
  EXPECT_EQ(find<QAbstractButton>("S9-02-retry")->text(), QStringLiteral("지금 다시 조사"));
  EXPECT_FALSE(find("S9-02-user")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(http_.requests("POST", "/api/v1/discovery/probe").size(), 1);  // 서버가 풀릴 때까지 다시 묻지 않는다
  // 상태 칸은 캔버스 '✕ 잠김'(실패 기호), 칸 아래 '423', 줄은 자물쇠
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->data(kIconRole).toString(), QStringLiteral("x-circle-fill"));
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->toolTip(), QStringLiteral("풀림 예상 14:58"));
  EXPECT_EQ(wiz_->probeRows()->item(0, 2)->data(kSubRole).toString(), QStringLiteral("423"));
  EXPECT_EQ(find("S9-02-icon")->property("iconName").toString(), QStringLiteral("lock-simple"));
  // 카메라 웹 화면에서 잠금을 풀었다 — [지금 다시 조사] 는 넣어 둔 계정 그대로 묻고, 되면 잠김 줄이 사라진다
  http_.route("POST", "/api/v1/discovery/probe", [](const auto&) { return Response::json(200, probeFor("admin")); });
  find<QAbstractButton>("S9-02-retry")->click();
  EXPECT_TRUE(waitFor([&] { return http_.requests("POST", "/api/v1/discovery/probe").size() == 2; }));
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->text(), QStringLiteral("완료"));
  EXPECT_FALSE(find("S9-02")->isVisibleTo(wiz_.get()));
  EXPECT_TRUE(find("S9-next")->isEnabled());
  EXPECT_EQ(find<QLabel>("discoverySummary")->text(), QStringLiteral("1대 완료"));
}


// 직접 입력: 공통 계정으로 조사해 줄을 만든다. 응답 없는 주소는 "응답 없음"으로 남고 고를 수 없다.
TEST_F(DiscoveryWizardTest, ManualProbe) {
  wiz_->setMode(DiscoveryWizard::Mode::Manual);
  find<QLineEdit>("S8-06-user")->setText(QStringLiteral("admin"));
  find<QLineEdit>("S8-06-password")->setText(QStringLiteral("pw"));
  find<QLineEdit>("S8-02-host")->setText(QStringLiteral("10.0.0.20"));
  find<QLineEdit>("S8-02-port")->setText(QStringLiteral("8080"));
  scanAndWait();
  const json req = http_.requests("POST", "/api/v1/discovery/probe")[0].json();
  EXPECT_EQ(req["host"], "10.0.0.20");
  EXPECT_EQ(req["port"], 8080);
  EXPECT_EQ(req["username"], "admin");
  ASSERT_EQ(wiz_->results()->rowCount(), 1);
  EXPECT_EQ(wiz_->results()->item(0, 1)->text(), QStringLiteral("10.0.0.20:8080"));
  EXPECT_EQ(wiz_->results()->item(0, 2)->text(), QStringLiteral("Hanbit Optics"));

  find<QLineEdit>("S8-02-host")->setText(QStringLiteral("10.0.60.9"));
  find<QLineEdit>("S8-02-port")->setText(QStringLiteral("80"));
  scanAndWait();
  ASSERT_EQ(wiz_->results()->rowCount(), 2);  // 결과는 한 표에 모인다
  EXPECT_EQ(wiz_->results()->item(1, 7)->text(), QStringLiteral("응답 없음"));
  EXPECT_EQ(wiz_->results()->item(1, 7)->data(kIconRole).toString(), QStringLiteral("x-circle-fill"));
  EXPECT_EQ(find<QLabel>("S8-02-status-word")->text(), QStringLiteral("응답 없음"));
  EXPECT_FALSE(wiz_->results()->item(1, 0)->isCheckable());
}

// IP 범위: 잘못된 범위는 알림만, 맞으면 각 주소를 조사하고 응답한 것만 표에 둔다.
TEST_F(DiscoveryWizardTest, RangeProbesEachAddress) {
  QSignalSpy notices(wiz_.get(), &DiscoveryWizard::notice);
  wiz_->setMode(DiscoveryWizard::Mode::Range);
  find<QLineEdit>("S8-02-from")->setText(QStringLiteral("10.0.60.9"));
  find<QLineEdit>("S8-02-to")->setText(QStringLiteral("10.0.60.1"));
  wiz_->startSearch();
  EXPECT_EQ(notices.size(), 1);
  EXPECT_TRUE(http_.requests("POST", "/api/v1/discovery/probe").isEmpty());

  find<QLineEdit>("S8-02-from")->setText(QStringLiteral("10.0.60.7"));
  find<QLineEdit>("S8-02-to")->setText(QStringLiteral("10.0.60.9"));
  find<QLineEdit>("S8-06-user")->setText(QStringLiteral("admin"));
  scanAndWait();
  EXPECT_EQ(http_.requests("POST", "/api/v1/discovery/probe").size(), 3);
  EXPECT_EQ(wiz_->results()->rowCount(), 2);  // 10.0.60.9 는 응답 없음 → 빠진다
}

// 고른 카메라 → S9 조사. 401 은 다시 시도하지 않고 계정을 받는다 → 다시 조사 → 프로파일 고르기 → 등록 → 지역 · 그룹.
TEST_F(DiscoveryWizardTest, ProbeAuthRetryPickAndRegister) {
  find<QLineEdit>("S8-06-user")->setText(QStringLiteral("admin"));
  find<QLineEdit>("S8-06-password")->setText(QStringLiteral("pw"));
  scanAndWait();
  find<QCheckBox>("S8-04-all")->click();
  wiz_->goProbe();
  EXPECT_EQ(wiz_->step(), DiscoveryWizard::Step::Probe);
  EXPECT_EQ(find("S8-01-2")->property("stepState").toString(), QStringLiteral("on"));
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  ASSERT_EQ(wiz_->targets().size(), 2u);
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->text(), QStringLiteral("완료"));
  EXPECT_EQ(wiz_->probeRows()->item(1, kStepCount + 1)->text(), QStringLiteral("인증 실패"));
  EXPECT_EQ(wiz_->probeRows()->item(1, 2)->text(), QStringLiteral("✕"));
  EXPECT_EQ(wiz_->probeRows()->item(1, 2)->data(kIconRole).toString(), QStringLiteral("x-circle-fill"));
  // 401 은 한 번 더 자동으로 묻고 2회째에 멈춘다(설계 S9-02 '401 2회면 자동 재시도 중지') — 1 + 2 = 3번
  EXPECT_EQ(http_.requests("POST", "/api/v1/discovery/probe").size(), 3);
  EXPECT_EQ(wiz_->targets()[1].auth_failures, 2);
  EXPECT_TRUE(find("S9-02")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find<QLabel>("S9-02-chip")->text(), QStringLiteral("401 · 2회 · 재시도 멈춤"));
  // 실패한 단계 칸 아래 HTTP 코드(캔버스 '401')
  EXPECT_EQ(wiz_->probeRows()->item(1, 2)->data(kSubRole).toString(), QStringLiteral("401"));
  EXPECT_EQ(wiz_->probeRows()->item(1, kStepCount + 1)->toolTip(), QStringLiteral("401 · 2회 · 재시도 멈춤"));

  // DCLogic rows[].pick — 표에서 카메라 행을 누르면 그 카메라의 사다리 · 권고로
  wiz_->show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(wiz_.get()));
  auto* table = find<QAbstractItemView>("S9-01");
  const QRect row1 = table->visualRect(wiz_->probeRows()->index(1, 0));
  ASSERT_TRUE(row1.isValid());
  QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, row1.center());
  EXPECT_EQ(wiz_->currentTarget(), 1);
  EXPECT_TRUE(find<QLabel>("S9-03-camera")->text().endsWith(QStringLiteral("10.0.0.6")));
  EXPECT_EQ(find<QLabel>("S9-03-empty")->text(), QStringLiteral("인증이 된 뒤 조사합니다"));
  EXPECT_EQ(find<QLabel>("S9-04-none")->text(), QStringLiteral("인증 뒤 표시"));
  const QRect row0 = table->visualRect(wiz_->probeRows()->index(0, 0));
  QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, row0.center());
  EXPECT_EQ(wiz_->currentTarget(), 0);
  EXPECT_EQ(find<QLabel>("S9-note")->text(), QStringLiteral("인증 안 된 1대는 배치만 진행"));
  EXPECT_EQ(find<QLabel>("discoverySummary")->text(), QStringLiteral("2대 중 1대 완료 · 1대 인증 실패"));

  // 첫 카메라: 자동 선택(main · sub) → 라이브를 main 으로, GOP 4초 → 권고
  wiz_->setCurrentTarget(0);
  EXPECT_EQ(wiz_->targets()[0].record, QStringLiteral("main"));
  EXPECT_EQ(wiz_->targets()[0].live, QStringLiteral("sub"));
  EXPECT_TRUE(find("S9-04-gop")->isVisibleTo(wiz_.get()));
  EXPECT_FALSE(find("S9-04-time")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find<QLabel>("S9-03-sessions")->text(), QStringLiteral("카메라 세션 2/3"));
  wiz_->pickProfile(QStringLiteral("main"), false);
  EXPECT_EQ(wiz_->targets()[0].live, QStringLiteral("main"));
  EXPECT_EQ(find<QLabel>("S9-03-sessions")->text(), QStringLiteral("카메라 세션 1/3"));
  EXPECT_EQ(wiz_->profileRows()->item(0, 7)->data(Qt::CheckStateRole).toInt(), Qt::Checked);
  // [그대로 두기] → kept(되돌리기만) → [되돌리기] → todo(DCLogic keepGop · resetGop)
  EXPECT_EQ(wiz_->recommendation(QStringLiteral("gop")), QStringLiteral("todo"));
  find<QAbstractButton>("S9-04-gop-keep")->click();
  EXPECT_EQ(wiz_->recommendation(QStringLiteral("gop")), QStringLiteral("kept"));
  EXPECT_TRUE(find("S9-04-gop")->isVisibleTo(wiz_.get()));
  EXPECT_FALSE(find("S9-04-gop-keep")->isVisibleTo(wiz_.get()));
  EXPECT_TRUE(find("S9-04-gop-reset")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find<QLabel>("S9-04-gop-text")->text(), QStringLiteral("40 (4초) 그대로"));  // 캔버스 '60 (3초) 그대로'
  find<QAbstractButton>("S9-04-gop-reset")->click();
  EXPECT_EQ(wiz_->recommendation(QStringLiteral("gop")), QStringLiteral("todo"));
  EXPECT_TRUE(find("S9-04-gop-keep")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find<QLabel>("S9-04-gop-text")->text(), QStringLiteral("40 (4초) → 10 (1초)"));
  find<QAbstractButton>("S9-04-gop-keep")->click();

  // 둘째: 계정을 다시 넣고 다시 조사
  find<QLineEdit>("S9-02-user")->setText(QStringLiteral("admin"));
  find<QLineEdit>("S9-02-password")->setText(QStringLiteral("right"));
  find<QAbstractButton>("S9-02-retry")->click();
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  EXPECT_EQ(wiz_->probeRows()->item(1, kStepCount + 1)->text(), QStringLiteral("완료"));
  EXPECT_FALSE(find("S9-02")->isVisibleTo(wiz_.get()));

  QSignalSpy intents(wiz_.get(), &DiscoveryWizard::intentRequested);
  wiz_->registerAll();
  ASSERT_TRUE(waitFor([&] { return intents.size() == 1; }));
  const auto posts = http_.requests("POST", "/api/v1/cameras");
  ASSERT_EQ(posts.size(), 2);
  const json a = posts[0].json(), b = posts[1].json();
  EXPECT_EQ(a["name"], "Gate");
  EXPECT_EQ(a["endpoint_ref"], "urn:uuid:5");
  EXPECT_EQ(a["record_profile"], "main");
  EXPECT_EQ(a["live_profile"], "main");
  EXPECT_EQ(a["password"], "pw");
  EXPECT_FALSE(a.contains("steps"));
  EXPECT_FALSE(a.contains("allow_basic_auth"));
  ASSERT_TRUE(a.contains("ladder"));  // 녹화 · 라이브가 같은 main 하나 — 3단계 없음
  EXPECT_EQ(a["ladder"].size(), 1u);
  EXPECT_EQ(a["ladder"][0]["profile"], "main");
  EXPECT_EQ(b["password"], "right");  // 이 카메라만 다른 계정
  EXPECT_EQ(intents[0][0].toString(), QStringLiteral("settings.open"));
  EXPECT_EQ(intents[0][1].toMap().value(QStringLiteral("page")).toString(), QStringLiteral("region_group"));
  EXPECT_EQ(wiz_->step(), DiscoveryWizard::Step::Search);  // 다음에 열면 처음부터
  EXPECT_TRUE(wiz_->found().empty());
}

// [배치만]: 인증 안 된 카메라는 조사 결과 없이 접속 정보만 등록. 등록 실패는 상태 칸에 남고 다음 단계로 가지 않는다.
TEST_F(DiscoveryWizardTest, PlaceOnlyAndRegisterFailure) {
  scanAndWait();
  wiz_->setSelected(QStringLiteral("10.0.0.6:80"), true);
  wiz_->goProbe();
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  find<QAbstractButton>("S9-02-place")->click();
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->text(), QStringLiteral("배치만"));
  EXPECT_EQ(find<QLabel>("S9-note")->text(), QStringLiteral("인증 안 된 1대는 배치만 진행"));

  http_.route("POST", "/api/v1/cameras", [](const auto&) { return Response::error(403, "forbidden", "권한"); });
  QSignalSpy intents(wiz_.get(), &DiscoveryWizard::intentRequested);
  wiz_->registerAll();
  ASSERT_TRUE(waitFor([&] { return find("S9-next")->isEnabled(); }));
  EXPECT_EQ(intents.size(), 0);
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->text(), QStringLiteral("등록 실패"));
  EXPECT_EQ(wiz_->targets()[0].register_error, QStringLiteral("권한 없음 — camera.manage"));
  const json body = http_.requests("POST", "/api/v1/cameras")[0].json();
  EXPECT_EQ(body["host"], "10.0.0.6");
  EXPECT_FALSE(body.contains("probe_state"));

  // [이전] — 검색 결과는 그대로
  find<QAbstractButton>("S9-back")->click();
  EXPECT_EQ(wiz_->step(), DiscoveryWizard::Step::Search);
  EXPECT_EQ(wiz_->found().size(), 3u);
}

// 검색 중에도 응답한 카메라는 표에 쌓인다(캔버스 '수집 중 · n'). 고른 것은 남지만 [다음] 은 잠기고 "선택 0대"(DCLogic selCount=0).
TEST_F(DiscoveryWizardTest, ScanCollectsRowsWhileRunningAndLocksNext) {
  http_.route("GET", "/api/v1/discovery/s1", [](const auto&) {
    return Response::json(200, {{"state", "running"},
                                {"devices", json::array({{{"ip", "10.0.0.5"},
                                                          {"endpoint_ref", "urn:uuid:5"},
                                                          {"xaddrs", {"http://10.0.0.5/onvif/device_service"}}}})}});
  });
  wiz_->startSearch();
  ASSERT_TRUE(waitFor([&] { return wiz_->results()->rowCount() == 1; }));
  EXPECT_EQ(phase(), QStringLiteral("running"));
  EXPECT_EQ(find<QLabel>("S8-04-count")->text(), QStringLiteral("수집 중 · 1"));
  EXPECT_TRUE(find<QLabel>("S8-02-status")->text().endsWith(QStringLiteral("응답 1")));
  wiz_->setSelected(QStringLiteral("urn:uuid:5"), true);
  EXPECT_FALSE(find("S8-next")->isEnabled());
  EXPECT_EQ(find<QLabel>("S8-06-count")->text(), QStringLiteral("· 선택 0대"));
  find<QAbstractButton>("S8-02-stop")->click();
  EXPECT_TRUE(find("S8-next")->isEnabled());
  EXPECT_EQ(find<QLabel>("S8-06-count")->text(), QStringLiteral("· 선택 1대"));
  EXPECT_EQ(find<QAbstractButton>("S8-next")->text(), QStringLiteral("다음: 기능 조사 · 1대"));
}

// 다시 검색이 오류면 직전 결과를 흐리게 남기고(표 잠김) 원인 + [다시 검색], 다시 검색이 되면 풀린다.
TEST_F(DiscoveryWizardTest, RescanErrorKeepsDimmedPreviousResults) {
  scanAndWait();
  ASSERT_EQ(wiz_->results()->rowCount(), 2);
  http_.route("POST", "/api/v1/discovery/scan", [](const auto&) { return Response::error(500, "internal", "검색 실패"); });
  scanAndWait();
  EXPECT_EQ(wiz_->results()->rowCount(), 2);
  EXPECT_FALSE(find("S8-04")->isEnabled());
  EXPECT_FALSE(find("S8-04")->toolTip().isEmpty());
  EXPECT_EQ(find<QLabel>("S8-02-status-word")->text(), QStringLiteral("검색하지 못했습니다"));
  EXPECT_TRUE(find<QLabel>("S8-02-status")->text().endsWith(QStringLiteral("직전 결과")));
  EXPECT_EQ(find("S8-04-state")->property("screenState").toString(), QStringLiteral("error"));
  EXPECT_TRUE(find("S8-02-scan")->isEnabled());
  http_.route("POST", "/api/v1/discovery/scan",
              [](const auto&) { return Response::json(202, {{"scan_id", "s1"}, {"state", "running"}}); });
  scanAndWait();
  EXPECT_TRUE(find("S8-04")->isEnabled());
  EXPECT_EQ(find("S8-04-state")->property("screenState").toString(), QStringLiteral("ready"));
}

// 조사 화면 이름은 "<제조사> <모델>"(조사가 알려 주면), 상태 칸은 단계 ms 합 "완료 · 0.7초", 시각 권고는 "+2.4초 · NTP 없음".
TEST_F(DiscoveryWizardTest, ProbeStatusTotalSecondsNtpAndName) {
  http_.route("POST", "/api/v1/discovery/probe", [](const auto&) {
    json p = probeFor("admin");
    for (auto& s : p["steps"]) s["ms"] = 70;
    p["time_offset_ms"] = 2400;
    p["date_time_type"] = "Manual";
    return Response::json(200, p);
  });
  scanAndWait();
  wiz_->setSelected(QStringLiteral("10.0.0.6:80"), true);
  wiz_->goProbe();
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  EXPECT_EQ(wiz_->probeRows()->item(0, 0)->text(), QStringLiteral("Hanbit Optics HB-N2310"));
  EXPECT_EQ(wiz_->probeRows()->item(0, 0)->data(kSubRole).toString(), QStringLiteral("10.0.0.6"));
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->text(), QStringLiteral("완료 · 0.7초"));
  EXPECT_EQ(wiz_->probeRows()->item(0, 1)->data(kSubRole).toString(), QStringLiteral("70"));
  EXPECT_EQ(find<QLabel>("S9-03-camera")->text(), QStringLiteral("Hanbit Optics HB-N2310 · 10.0.0.6"));
  EXPECT_TRUE(find("S9-04-time")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find<QLabel>("S9-04-time-text")->text(), QStringLiteral("+2.4초 · NTP 없음"));
  EXPECT_EQ(find<QAbstractButton>("S9-04-time-apply")->text(),
            QStringLiteral("NTP 를 서버 %1 으로").arg(rest_.baseUrl().host()));
}

// 조사는 동기다(PRD R12 POST /discovery/probe — 응답이 결과). 서버가 단계 진행을 보내지 않으므로 조사 중에는 단계 수 없는 진행
// (상태 칸 "조사 중 · n초" · 경과 시간 · [조사 취소])을 보이고, 응답이 오면 결과를 그린다. 옛 시험(202 probe_id → GET
// /discovery/probe/{id} 폴링 · "4/10")은 PRD 에 없는 길이라 이 시험으로 옮겼다(총괄 11:4x 결정 ②).
TEST_F(DiscoveryWizardTest, SyncProbeShowsElapsedThenResult) {
  http_.route("POST", "/api/v1/discovery/probe", [](const auto&) {
    json done = probeFor("admin");
    for (auto& s : done["steps"]) s["ms"] = 70;
    Response r = Response::json(200, done);
    r.delay_ms = 2500;
    return r;
  });
  scanAndWait();
  wiz_->setSelected(QStringLiteral("urn:uuid:5"), true);
  wiz_->goProbe();
  ASSERT_TRUE(probing());
  auto* st = wiz_->probeRows()->item(0, kStepCount + 1);
  EXPECT_EQ(st->text(), QStringLiteral("조사 중 · 0초"));
  EXPECT_EQ(st->data(kIconRole).toString(), QStringLiteral("circle-notch"));
  EXPECT_EQ(st->data(kTokenRole).toString(), QStringLiteral("ac"));
  EXPECT_TRUE(st->toolTip().contains(QStringLiteral("상한 10초")));  // RestClient 기본 시간 초과
  EXPECT_EQ(wiz_->probeRows()->item(0, 4)->text(), QStringLiteral("·"));  // 단계는 응답이 와야 안다
  EXPECT_EQ(find<QLabel>("discoverySummary")->text(), QStringLiteral("1대 진행 중"));
  EXPECT_TRUE(find("S9-01-cancel")->isVisibleTo(wiz_.get()));
  EXPECT_FALSE(find("S9-next")->isEnabled());  // 조사가 끝난 카메라가 없다
  // 경과 시간이 1초마다 늘어난다(표를 다시 만들지 않고 상태 칸만)
  // (타이머가 조금 이르거나 늦으면 0초 → 2초로 건너뛸 수 있어 정확히 1초가 아니라 「늘었다」 를 본다)
  ASSERT_TRUE(waitFor([&] {
    const QString s = wiz_->probeRows()->item(0, kStepCount + 1)->text();
    return s.startsWith(QStringLiteral("조사 중 · ")) && s != QStringLiteral("조사 중 · 0초");
  }));
  ASSERT_TRUE(waitFor([&] { return !probing(); }, 10000));
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->text(), QStringLiteral("완료 · 0.7초"));
  EXPECT_FALSE(find("S9-01-cancel")->isVisibleTo(wiz_.get()));
  EXPECT_TRUE(find("S9-next")->isEnabled());
  EXPECT_EQ(http_.requests("POST", QStringLiteral("/api/v1/discovery/probe")).size(), 1);
  for (const auto& r : http_.requests()) EXPECT_FALSE(r.path.startsWith(QStringLiteral("/api/v1/discovery/probe/"))) << r.path.toStdString();
}

// [조사 취소] 는 기다리기를 멈추고(늦은 응답은 버린다) [다시 조사] 를 준다. 클라이언트 시간 초과는 「시간 초과」 로 따로 알린다.
TEST_F(DiscoveryWizardTest, SyncProbeCancelAndTimeout) {
  int delay = 3000;
  http_.route("POST", "/api/v1/discovery/probe", [&](const auto&) {
    Response r = Response::json(200, probeFor("admin"));
    r.delay_ms = delay;
    return r;
  });
  scanAndWait();
  wiz_->setSelected(QStringLiteral("urn:uuid:5"), true);
  wiz_->goProbe();
  ASSERT_TRUE(probing());
  find<QAbstractButton>("S9-01-cancel")->click();
  EXPECT_FALSE(probing());
  auto* st = wiz_->probeRows()->item(0, kStepCount + 1);
  EXPECT_EQ(st->text(), QStringLiteral("취소됨"));
  EXPECT_TRUE(st->toolTip().contains(QStringLiteral("다시 조사")));
  EXPECT_FALSE(find("S9-01-cancel")->isVisibleTo(wiz_.get()));
  EXPECT_TRUE(find("S9-02")->isVisibleTo(wiz_.get()));  // [다시 조사] 줄

  rest_.setTimeoutMs(300);
  wiz_->reprobe(0);
  ASSERT_TRUE(probing());
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  st = wiz_->probeRows()->item(0, kStepCount + 1);
  EXPECT_EQ(st->text(), QStringLiteral("시간 초과"));
  EXPECT_EQ(st->data(kIconRole).toString(), QStringLiteral("x-circle-fill"));
  EXPECT_TRUE(st->toolTip().contains(QStringLiteral("0.3초 안에 끝나지 않았습니다"))) << st->toolTip().toStdString();
  EXPECT_TRUE(st->toolTip().contains(QStringLiteral("다시 조사")));

  // 다시 조사하면 결과를 그린다
  rest_.setTimeoutMs(10000);
  delay = 0;
  wiz_->reprobe(0);
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  EXPECT_TRUE(wiz_->probeRows()->item(0, kStepCount + 1)->text().startsWith(QStringLiteral("완료")));
}

// 조사 요청 자체가 실패: 500 = 상태 칸 "조사 오류" + 원인 툴팁 · 오류 줄([다시 조사]), 404 = 서버 준비 중 카드,
// 403 = 권한 없음 카드(공통 규칙 화면 상태).
TEST_F(DiscoveryWizardTest, ProbeRequestErrorsShowCauseAndRetry) {
  int status = 500;
  http_.route("POST", "/api/v1/discovery/probe", [&](const auto&) {
    if (status == 200) return Response::json(200, probeFor("admin"));
    return Response::error(status, status == 404 ? "not_found" : status == 403 ? "forbidden" : "internal",
                           QStringLiteral("조사 실패"));
  });
  scanAndWait();
  wiz_->setSelected(QStringLiteral("urn:uuid:5"), true);
  wiz_->goProbe();
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  auto* st = wiz_->probeRows()->item(0, kStepCount + 1);
  EXPECT_EQ(st->text(), QStringLiteral("조사 오류"));
  EXPECT_EQ(st->data(kIconRole).toString(), QStringLiteral("x-circle-fill"));
  EXPECT_TRUE(st->toolTip().contains(QStringLiteral("HTTP 500")));
  EXPECT_TRUE(st->toolTip().contains(QStringLiteral("다시 조사")));
  EXPECT_TRUE(wiz_->probeRows()->item(0, 1)->toolTip().contains(QStringLiteral("조사하지 못함")));
  EXPECT_TRUE(find("S9-02")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find("S9-02")->property("authState").toString(), QStringLiteral("error"));
  EXPECT_EQ(find<QLabel>("S9-02-title")->text(), QStringLiteral("조사하지 못했습니다"));
  EXPECT_TRUE(find<QLabel>("S9-02-chip")->text().startsWith(QStringLiteral("HTTP 500")));
  EXPECT_FALSE(find("S9-02-user")->isVisibleTo(wiz_.get()));
  EXPECT_FALSE(find("S9-01-state")->isVisibleTo(wiz_.get()));
  // [다시 조사] — 서버가 되살아났다
  status = 200;
  find<QAbstractButton>("S9-02-retry")->click();
  ASSERT_TRUE(waitFor([&] { return !probing() && wiz_->probeRows()->item(0, kStepCount + 1)->text() == QStringLiteral("완료"); }));
  EXPECT_FALSE(find("S9-02")->isVisibleTo(wiz_.get()));

  // 서버에 조사 엔드포인트가 없다(404) — 모든 카메라가 그렇다면 서버 준비 중 카드
  status = 404;
  wiz_->reprobe(0);
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->text(), QStringLiteral("서버 준비 중"));
  EXPECT_TRUE(find("S9-01-state")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find<ui::kit::ScreenState>("S9-01-state")->state(), SState::ServerPending);
  EXPECT_FALSE(find("S9-02")->isVisibleTo(wiz_.get()));
  // 권한 없음(403)
  status = 403;
  wiz_->reprobe(0);
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->text(), QStringLiteral("권한 없음"));
  EXPECT_EQ(find<ui::kit::ScreenState>("S9-01-state")->state(), SState::NoPermission);
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->toolTip(), QStringLiteral("권한: camera.discover 필요"));
}

// 권고 적용(DCLogic applyGop · resetGop · setNtp): [카메라에 적용] → POST /discovery/encoder(gov = fps) → 초록 카드
// "10 (1초) 적용됨" · 표 GOP 가 바뀜 · [되돌리기] → 원래 값으로 다시 POST. [NTP 를 서버 …] → POST /discovery/ntp → "NTP … · 오차 0.1초".
TEST_F(DiscoveryWizardTest, GopApplyUndoAndNtpSet) {
  http_.route("POST", "/api/v1/discovery/probe", [](const auto&) {
    json p = probeFor("admin");
    p["time_offset_ms"] = 2400;
    p["date_time_type"] = "Manual";
    return Response::json(200, p);
  });
  http_.route("POST", "/api/v1/discovery/encoder", [](const FakeHttpServer::Request& r) {
    return Response::json(200, {{"profile", r.json()["profile"]}, {"gov", r.json()["gov"]}});
  });
  http_.route("POST", "/api/v1/discovery/ntp", [](const FakeHttpServer::Request& r) {
    return Response::json(200, {{"ntp_server", r.json()["ntp_server"]}, {"offset_ms", 100}});
  });
  find<QLineEdit>("S8-06-user")->setText(QStringLiteral("admin"));
  find<QLineEdit>("S8-06-password")->setText(QStringLiteral("pw"));
  scanAndWait();
  wiz_->setSelected(QStringLiteral("urn:uuid:5"), true);
  wiz_->goProbe();
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  EXPECT_EQ(find<QLabel>("S9-04-gop-text")->text(), QStringLiteral("40 (4초) → 10 (1초)"));
  EXPECT_TRUE(find("S9-04-gop-apply")->isEnabled());

  find<QAbstractButton>("S9-04-gop-apply")->click();
  ASSERT_TRUE(waitFor([&] { return wiz_->recommendation(QStringLiteral("gop")) == QStringLiteral("applied"); }));
  const json put = http_.requests("POST", "/api/v1/discovery/encoder")[0].json();
  EXPECT_EQ(put["profile"], "main");
  EXPECT_EQ(put["gov"], 10);
  EXPECT_EQ(put["username"], "admin");
  EXPECT_EQ(put["onvif_url"], "http://10.0.0.5/onvif/device_service");
  EXPECT_EQ(find("S9-04-gop")->property("recState").toString(), QStringLiteral("applied"));
  EXPECT_EQ(find<QLabel>("S9-04-gop-text")->text(), QStringLiteral("10 (1초) 적용됨"));
  EXPECT_EQ(find("S9-04-gop-icon")->property("iconName").toString(), QStringLiteral("check-circle-fill"));
  EXPECT_TRUE(find("S9-04-gop")->isVisibleTo(wiz_.get()));
  EXPECT_FALSE(find("S9-04-gop-apply")->isVisibleTo(wiz_.get()));
  EXPECT_FALSE(find("S9-04-gop-keep")->isVisibleTo(wiz_.get()));
  EXPECT_TRUE(find("S9-04-gop-reset")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(wiz_->profileRows()->item(0, 5)->text(), QStringLiteral("10 (1.0초)"));  // 표 GOP 도 따라간다
  EXPECT_TRUE(wiz_->profileRows()->item(0, 5)->data(kIconRole).toString().isEmpty());  // 주의 표시가 사라진다

  find<QAbstractButton>("S9-04-gop-reset")->click();
  ASSERT_TRUE(waitFor([&] { return wiz_->recommendation(QStringLiteral("gop")) == QStringLiteral("todo"); }));
  ASSERT_EQ(http_.requests("POST", "/api/v1/discovery/encoder").size(), 2);
  EXPECT_EQ(http_.requests("POST", "/api/v1/discovery/encoder")[1].json()["gov"], 40);
  EXPECT_EQ(find<QLabel>("S9-04-gop-text")->text(), QStringLiteral("40 (4초) → 10 (1초)"));
  EXPECT_EQ(wiz_->profileRows()->item(0, 5)->text(), QStringLiteral("40 (4.0초)"));

  // NTP — 접속한 서버 주소로(NIC 목록이 없으면 baseUrl 호스트)
  const QString server = rest_.baseUrl().host();
  find<QAbstractButton>("S9-04-time-apply")->click();
  ASSERT_TRUE(waitFor([&] { return wiz_->recommendation(QStringLiteral("time")) == QStringLiteral("set"); }));
  EXPECT_EQ(http_.requests("POST", "/api/v1/discovery/ntp")[0].json()["ntp_server"], server.toStdString());
  EXPECT_EQ(find("S9-04-time")->property("recState").toString(), QStringLiteral("set"));
  EXPECT_EQ(find<QLabel>("S9-04-time-text")->text(), QStringLiteral("NTP %1 · 오차 0.1초").arg(server));
  EXPECT_EQ(find("S9-04-time-icon")->property("iconName").toString(), QStringLiteral("check-circle-fill"));
  EXPECT_FALSE(find("S9-04-time-apply")->isVisibleTo(wiz_.get()));

  // 서버에 적용 엔드포인트가 없으면(404) 서버 준비 중 — 버튼이 잠기고 툴팁에 엔드포인트
  http_.route("POST", "/api/v1/discovery/encoder", [](const auto&) { return Response::error(404, "not_found", "없음"); });
  QSignalSpy notices(wiz_.get(), &DiscoveryWizard::notice);
  find<QAbstractButton>("S9-04-gop-apply")->click();
  ASSERT_TRUE(waitFor([&] { return find("S9-04-gop-apply")->property("screenState") == QStringLiteral("server_pending"); }));
  EXPECT_FALSE(find("S9-04-gop-apply")->isEnabled());
  EXPECT_EQ(find("S9-04-gop-apply")->toolTip(), QStringLiteral("서버 준비 중 — POST /api/v1/discovery/encoder"));
  EXPECT_EQ(wiz_->recommendation(QStringLiteral("gop")), QStringLiteral("todo"));
  EXPECT_FALSE(notices.isEmpty());
}

// 사다리(DCLogic pickRec · pickLive · pickThird · pickThirdNone): 카드 · 세션 수 · 표 라디오 · 등록 ladder 가 따라간다.
TEST_F(DiscoveryWizardTest, LadderPicksThirdNoneAndSessions) {
  http_.route("POST", "/api/v1/discovery/probe", [](const auto&) {
    json p = probeFor("admin");
    p["media_profiles"].push_back({{"token", "mid"}, {"codec", "h265"}, {"width", 1280}, {"height", 720}, {"fps", 10}, {"gov", 10}});
    return Response::json(200, p);
  });
  scanAndWait();
  wiz_->setSelected(QStringLiteral("urn:uuid:5"), true);
  wiz_->goProbe();
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  // 자동: 녹화 main · 라이브 sub · 3단계 = 남은 것 중 가장 큰 mid
  EXPECT_EQ(wiz_->targets()[0].third, QStringLiteral("mid"));
  EXPECT_EQ(find<QLabel>("S9-03-sessions")->text(), QStringLiteral("카메라 세션 3/3"));
  EXPECT_EQ(find<QLabel>("S9-03-sessions")->property("tone").toString(), QStringLiteral("evt"));
  auto* third_res = find<QFrame>("S9-03-third")->findChildren<QLabel*>()[1];
  EXPECT_EQ(third_res->text(), QStringLiteral("1280×720"));
  EXPECT_EQ(wiz_->profileRows()->item(2, 8)->data(Qt::CheckStateRole).toInt(), Qt::Checked);
  EXPECT_TRUE(wiz_->profileRows()->item(2, 8)->data(kAutoRole).toBool());

  // [3단계 안 씀] → "안 씀 · 세션 1개 절약", 세션 2/3, 카드 꺼짐
  find<QAbstractButton>("S9-03-third-none")->click();
  EXPECT_EQ(wiz_->targets()[0].third, QStringLiteral("none"));
  EXPECT_TRUE(find<QAbstractButton>("S9-03-third-none")->isChecked());
  EXPECT_EQ(third_res->text(), QStringLiteral("안 씀"));
  EXPECT_EQ(find<QFrame>("S9-03-third")->findChildren<QLabel*>()[2]->text(), QStringLiteral("세션 1개 절약"));
  EXPECT_FALSE(find("S9-03-third")->property("active").toBool());
  EXPECT_EQ(find<QLabel>("S9-03-sessions")->text(), QStringLiteral("카메라 세션 2/3"));
  EXPECT_EQ(wiz_->profileRows()->item(2, 8)->data(Qt::CheckStateRole).toInt(), Qt::Unchecked);

  // 표의 3단계 칸 → 다시 그 프로파일, 녹화 칸 → 녹화를 sub 로(pickRec)
  wiz_->pickThird(QStringLiteral("mid"));
  EXPECT_FALSE(find<QAbstractButton>("S9-03-third-none")->isChecked());
  EXPECT_EQ(find<QLabel>("S9-03-sessions")->text(), QStringLiteral("카메라 세션 3/3"));
  wiz_->pickProfile(QStringLiteral("sub"), true);
  EXPECT_EQ(wiz_->targets()[0].record, QStringLiteral("sub"));
  EXPECT_EQ(find<QFrame>("S9-03-record")->findChildren<QLabel*>()[1]->text(), QStringLiteral("640×360"));
  EXPECT_EQ(find<QLabel>("S9-03-sessions")->text(), QStringLiteral("카메라 세션 2/3"));  // sub · mid
  wiz_->pickProfile(QStringLiteral("nope"), true);  // 없는 토큰은 무시
  EXPECT_EQ(wiz_->targets()[0].record, QStringLiteral("sub"));

  QSignalSpy intents(wiz_.get(), &DiscoveryWizard::intentRequested);
  wiz_->pickThird(QStringLiteral("none"));
  wiz_->registerAll();
  ASSERT_TRUE(waitFor([&] { return intents.size() == 1; }));
  const json body = http_.requests("POST", "/api/v1/cameras")[0].json();
  EXPECT_EQ(body["record_profile"], "sub");
  ASSERT_EQ(body["ladder"].size(), 1u);  // 녹화 · 라이브가 같은 sub, 3단계 안 씀
}

// basic_only: RTSP Basic 만 되는 카메라는 ⚠ basic_only · 카메라별 [이 카메라 Basic 허용](경고 글) — 허용해야 조사 결과로 등록,
// 허용하지 않으면 접속 정보만(배치만).
TEST_F(DiscoveryWizardTest, BasicOnlyNeedsPerCameraAllow) {
  http_.route("POST", "/api/v1/discovery/probe", [](const auto&) {
    json p = probeFor("admin");
    p["basic_only"] = true;
    return Response::json(200, p);
  });
  scanAndWait();
  for (const char* k : {"urn:uuid:5", "10.0.0.6:80"}) wiz_->setSelected(QString::fromLatin1(k), true);
  wiz_->goProbe();
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  auto* st = wiz_->probeRows()->item(0, kStepCount + 1);
  EXPECT_EQ(st->text(), QStringLiteral("basic_only"));
  EXPECT_EQ(st->data(kIconRole).toString(), QStringLiteral("triangle-fill"));
  EXPECT_EQ(st->data(kTokenRole).toString(), QStringLiteral("evt"));
  EXPECT_TRUE(find("S9-01-basic")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find<QLabel>("S9-01-basic-state")->text(), QStringLiteral("허용하지 않으면 배치만"));
  EXPECT_EQ(find<QLabel>("S9-note")->text(), QStringLiteral("Basic 을 허용하지 않은 2대는 배치만 진행"));
  find<QAbstractButton>("S9-01-basic-allow")->click();  // 첫 카메라만 허용
  EXPECT_TRUE(wiz_->targets()[0].allow_basic);
  EXPECT_FALSE(wiz_->targets()[1].allow_basic);
  EXPECT_EQ(wiz_->probeRows()->item(0, kStepCount + 1)->text(), QStringLiteral("완료"));
  EXPECT_EQ(find<QLabel>("S9-note")->text(), QStringLiteral("Basic 을 허용하지 않은 1대는 배치만 진행"));
  wiz_->setCurrentTarget(0);
  EXPECT_EQ(find("S9-01-basic")->property("target").toInt(), 0);
  EXPECT_EQ(find<QLabel>("S9-01-basic-state")->text(), QStringLiteral("허용 · 평문 자격 증명 · 감사 기록"));
  EXPECT_EQ(find<QLabel>("S9-01-basic-state")->property("tone").toString(), QStringLiteral("evt"));

  QSignalSpy intents(wiz_.get(), &DiscoveryWizard::intentRequested);
  wiz_->registerAll();
  ASSERT_TRUE(waitFor([&] { return intents.size() == 1; }));
  const auto posts = http_.requests("POST", "/api/v1/cameras");
  ASSERT_EQ(posts.size(), 2);
  EXPECT_EQ(posts[0].json()["allow_basic_auth"], true);
  EXPECT_EQ(posts[0].json()["probe_state"], "ok");
  EXPECT_FALSE(posts[1].json().contains("allow_basic_auth"));
  EXPECT_FALSE(posts[1].json().contains("probe_state"));  // 허용하지 않은 카메라는 접속 정보만
}

// 검색 위치(S8-03) · 망 다름(DCLogic useEth2): NIC 목록을 받으면 고를 수 있고 검색 본문에 nic, 응답 0 + 고른 NIC 이 카메라
// 대역에 닿지 않으면 "⚠ 응답 0 · 망 다름" · 망 다름 줄 · [eth2 로 다시 검색] → eth2 로 다시 검색, [IP 범위로 검색] → 결과 보기.
TEST_F(DiscoveryWizardTest, NicListAndNetMismatch) {
  http_.route("GET", "/api/v1/system/nics", [](const auto&) {
    return Response::json(200, {{"node", "NODE-A"},
                                {"nics", {{{"name", "eth1"}, {"cidr", "10.0.0.0/16"}, {"address", "10.0.0.10"}},
                                          {{"name", "eth2"}, {"cidr", "192.168.10.0/24"}, {"address", "192.168.10.1"}}}},
                                {"camera_subnets", {"10.0.0.0/16", "192.168.10.0/24"}}});
  });
  DiscoveryWizard::Deps deps;
  deps.rest = &rest_;
  deps.poll_ms = 10;
  wiz_ = std::make_unique<DiscoveryWizard>(deps);
  ASSERT_TRUE(waitFor([&] { return find("S8-03")->isEnabled(); }));
  auto* nic = find<QComboBox>("S8-03");
  ASSERT_EQ(nic->count(), 2);
  EXPECT_EQ(nic->itemText(0), QStringLiteral("서버 NODE-A · eth1 10.0.0.0/16"));
  EXPECT_EQ(find("S8-03")->property("screenState").toString(), QStringLiteral("ready"));
  EXPECT_EQ(wiz_->nic(), QStringLiteral("eth1"));

  http_.route("GET", "/api/v1/discovery/s1",
              [](const auto&) { return Response::json(200, {{"state", "done"}, {"devices", json::array()}}); });
  scanAndWait();
  EXPECT_EQ(http_.requests("POST", "/api/v1/discovery/scan").back().json()["nic"], "eth1");
  EXPECT_EQ(find<QLabel>("S8-02-status-word")->text(), QStringLiteral("응답 0"));
  EXPECT_EQ(find<QLabel>("S8-02-status")->text(), QStringLiteral("망 다름"));
  EXPECT_EQ(find("S8-02-status-icon")->property("iconToken").toString(), QStringLiteral("evt"));
  EXPECT_TRUE(find("S8-03-net")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find<QLabel>("S8-03-net-text")->text(), QStringLiteral("eth1 10.0.0.0/16 · 대상 192.168.10.0/24"));
  EXPECT_EQ(find<QAbstractButton>("S8-03-net-switch")->text(), QStringLiteral("eth2 로 다시 검색"));
  EXPECT_EQ(find<QLabel>("S8-04-empty-title")->text(), QStringLiteral("이 대역에서 응답 없음"));
  EXPECT_EQ(find<QLabel>("S8-04-empty-sub")->text(), QStringLiteral("대상 192.168.10.0/24 · eth1 에서 닿지 않음"));

  // [eth2 로 다시 검색] — NIC 을 바꿔 다시 검색(view = scan), 이번엔 응답이 있다
  http_.route("GET", "/api/v1/discovery/s1", [](const auto&) {
    return Response::json(200, {{"state", "done"},
                                {"devices", json::array({{{"ip", "192.168.10.5"},
                                                          {"endpoint_ref", "urn:uuid:9"},
                                                          {"xaddrs", {"http://192.168.10.5/onvif/device_service"}}}})}});
  });
  find<QAbstractButton>("S8-03-net-switch")->click();
  EXPECT_EQ(wiz_->nic(), QStringLiteral("eth2"));
  EXPECT_FALSE(find("S8-03-net")->isVisibleTo(wiz_.get()));
  ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("done"); }));
  EXPECT_EQ(http_.requests("POST", "/api/v1/discovery/scan").back().json()["nic"], "eth2");
  EXPECT_EQ(wiz_->results()->rowCount(), 1);
  EXPECT_FALSE(find("S8-03-net")->isVisibleTo(wiz_.get()));

  // 다시 eth1 · 응답 0 → [IP 범위로 검색] 은 방식만 바꾸고 결과 보기로(망 다름 줄도 닫힘)
  http_.route("GET", "/api/v1/discovery/s1",
              [](const auto&) { return Response::json(200, {{"state", "done"}, {"devices", json::array()}}); });
  wiz_->reset();
  wiz_->setNic(QStringLiteral("eth1"));
  scanAndWait();
  ASSERT_TRUE(find("S8-03-net")->isVisibleTo(wiz_.get()));
  find<QAbstractButton>("S8-03-net-range")->click();
  EXPECT_EQ(wiz_->mode(), DiscoveryWizard::Mode::Range);
  EXPECT_FALSE(find("S8-03-net")->isVisibleTo(wiz_.get()));
  EXPECT_FALSE(find("S8-04-empty")->isVisibleTo(wiz_.get()));
}

// 조사 원본(S9-06): 재조사하면 앞 결과와 지금 결과를 나란히(설계 '재조사 전후 비교'), 처음이면 하나.
TEST_F(DiscoveryWizardTest, RawJsonComparesBeforeAndAfterReprobe) {
  int n = 0;
  http_.route("POST", "/api/v1/discovery/probe", [&](const auto&) {
    json p = probeFor("admin");
    p["firmware"] = ++n == 1 ? "1.0" : "2.0";
    return Response::json(200, p);
  });
  scanAndWait();
  wiz_->setSelected(QStringLiteral("urn:uuid:5"), true);
  wiz_->goProbe();
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  find<QAbstractButton>("S9-06")->click();
  auto* dlg = wiz_->findChild<QDialog*>(QStringLiteral("S9-06-dialog"));
  ASSERT_NE(dlg, nullptr);
  EXPECT_FALSE(dlg->property("compare").toBool());
  EXPECT_EQ(dlg->findChild<QPlainTextEdit*>(QStringLiteral("S9-06-before")), nullptr);
  dlg->close();
  QApplication::processEvents();

  find<QAbstractButton>("S9-01-reprobe")->click();
  ASSERT_TRUE(waitFor([&] { return !probing() && n == 2; }));
  find<QAbstractButton>("S9-06")->click();
  QDialog* cmp = nullptr;
  for (auto* d : wiz_->findChildren<QDialog*>(QStringLiteral("S9-06-dialog")))
    if (d->property("compare").toBool()) cmp = d;
  ASSERT_NE(cmp, nullptr);
  auto* before = cmp->findChild<QPlainTextEdit*>(QStringLiteral("S9-06-before"));
  auto* after = cmp->findChild<QPlainTextEdit*>(QStringLiteral("S9-06-after"));
  ASSERT_NE(before, nullptr);
  ASSERT_NE(after, nullptr);
  EXPECT_TRUE(before->toPlainText().contains(QStringLiteral("\"1.0\"")));
  EXPECT_TRUE(after->toPlainText().contains(QStringLiteral("\"2.0\"")));
  cmp->close();
}

// 결과 표의 비고 렌더링: 서버가 default_password 를 주면 "기본 비밀번호 의심"(triangle-fill · evt) — 고를 수 있다.
TEST_F(DiscoveryWizardTest, DefaultPasswordNoteInTable) {
  http_.route("GET", "/api/v1/discovery/s1", [](const auto&) {
    return Response::json(200, {{"state", "done"},
                                {"devices", json::array({{{"ip", "10.0.40.12"},
                                                          {"endpoint_ref", "urn:uuid:c"},
                                                          {"xaddrs", {"http://10.0.40.12:8080/onvif/device_service"}},
                                                          {"default_password", true}}})}});
  });
  scanAndWait();
  ASSERT_EQ(wiz_->results()->rowCount(), 1);
  auto* note = wiz_->results()->item(0, 7);
  EXPECT_EQ(note->text(), QStringLiteral("기본 비밀번호 의심"));
  EXPECT_EQ(note->data(kIconRole).toString(), QStringLiteral("triangle-fill"));
  EXPECT_EQ(note->data(kTokenRole).toString(), QStringLiteral("evt"));
  EXPECT_TRUE(wiz_->results()->item(0, 0)->isCheckable());
  EXPECT_EQ(wiz_->results()->item(0, 1)->text(), QStringLiteral("10.0.40.12:8080"));
}

// 설치: 설정 페이지 discovery · camera.add 의도 · Ctrl+Shift+D 동작.
TEST(DiscoveryInstall, RegistersSettingsPageIntentAndAction) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installDiscovery(ctx);
  EXPECT_TRUE(host.hasIntent(QStringLiteral("camera.add")));
  EXPECT_TRUE(window.settingsPageIds().contains(QStringLiteral("discovery")));
  QAction* a = registry.action(QStringLiteral("camera.add"));
  ASSERT_NE(a, nullptr);
  EXPECT_EQ(a->shortcut(), QKeySequence(QStringLiteral("Ctrl+Shift+D")));

  host.invoke(QStringLiteral("camera.add"));
  EXPECT_EQ(window.workspace(), Workspace::Settings);
  EXPECT_EQ(window.currentSettingsPage(), QStringLiteral("discovery"));
  auto* wizard = window.findChild<DiscoveryWizard*>(QStringLiteral("discoveryWizard"));
  ASSERT_NE(wizard, nullptr);
  EXPECT_NE(wizard->findChild<QWidget*>(QStringLiteral("S8")), nullptr);
  emit wizard->closeRequested();
  EXPECT_EQ(window.workspace(), Workspace::Live);
}

// 서버가 auth_failed(403 · 인증 Fault 포함)로 조사를 멈추면 클라이언트는 다시 조사하지 않는다 — 조사 한 번 자격 증명 ≤ 2 를
// 또 보내면 3회에 잠그는 카메라가 잠긴다(총괄 U-054 · 설계 S9-02). 401 과 같은 「인증 실패」 칸 · 계정 다시 입력.
TEST_F(DiscoveryWizardTest, ServerAuthFailedShowsAuthFailureWithoutAutoReprobe) {
  const std::pair<const char*, const char*> cases[] = {
      {"HTTP 403", "403 · 1회 · 재시도 멈춤"},
      {"HTTP 400 ter:FailedAuthentication The security token could not be authenticated", "인증 거절 · 1회 · 재시도 멈춤"}};
  for (const auto& [err, chip] : cases) {
    SCOPED_TRACE(err);
    reject_ = err;
    polls_ = 0;
    http_.clearRequests();
    wiz_ = std::make_unique<DiscoveryWizard>(DiscoveryWizard::Deps{.rest = &rest_, .poll_ms = 10});
    wiz_->resize(1440, 860);
    find<QLineEdit>("S8-06-user")->setText(QStringLiteral("admin"));
    find<QLineEdit>("S8-06-password")->setText(QStringLiteral("pw"));
    scanAndWait();
    find<QCheckBox>("S8-04-all")->click();
    wiz_->goProbe();
    ASSERT_TRUE(waitFor([&] { return !probing(); }));
    ASSERT_EQ(wiz_->targets().size(), 2u);
    EXPECT_EQ(wiz_->probeRows()->item(1, kStepCount + 1)->text(), QStringLiteral("인증 실패"));
    EXPECT_EQ(http_.requests("POST", "/api/v1/discovery/probe").size(), 2);  // 카메라마다 한 번 — 재조사 0회
    EXPECT_EQ(wiz_->targets()[1].auth_failures, 1);
    EXPECT_TRUE(find("S9-02")->isVisibleTo(wiz_.get()));
    EXPECT_EQ(find<QLabel>("S9-02-title")->text(), QStringLiteral("인증 실패"));
    EXPECT_EQ(find<QLabel>("S9-02-chip")->text(), QString::fromUtf8(chip));
    EXPECT_TRUE(find("S9-02-user")->isVisibleTo(wiz_.get()));  // 계정 다시 입력
  }
}

// GOP 적용이 카메라 인증 잠금으로 보내지지 않으면(ed49 — 502 camera_failed reason auth_locked · retry_ms, R3.4-5) 「인증 실패」 ·
// 서버 문장이 아니라 설계 S9-02 잠김 문구 「카메라 잠김 · 풀림 예상 HH:mm」(지금 + retry_ms)로 알린다(총괄 U-054 덧).
TEST_F(DiscoveryWizardTest, GopApplyAuthLockedShowsCameraLocked) {
  http_.route("POST", "/api/v1/discovery/encoder", [](const auto&) {
    return Response::json(
        502, {{"error",
               {{"code", "camera_failed"},
                {"message", "카메라 계정 잠금을 막으려고 보내지 않았다 — 이 카메라의 인증 거절이 이어졌거나 다른 연결이 계정을 확인하는 중"},
                {"details", {{"reason", "auth_locked"}, {"retry_ms", 180000}}}}}});
  });
  find<QLineEdit>("S8-06-user")->setText(QStringLiteral("admin"));
  find<QLineEdit>("S8-06-password")->setText(QStringLiteral("pw"));
  scanAndWait();
  wiz_->setSelected(QStringLiteral("urn:uuid:5"), true);
  wiz_->goProbe();
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
  ASSERT_TRUE(find("S9-04-gop-apply")->isEnabled());
  QSignalSpy notices(wiz_.get(), &DiscoveryWizard::notice);
  const QString before = QDateTime::currentDateTime().addMSecs(180000).toString(QStringLiteral("HH:mm"));
  find<QAbstractButton>("S9-04-gop-apply")->click();
  ASSERT_TRUE(waitFor([&] { return !notices.isEmpty(); }));
  const QString after = QDateTime::currentDateTime().addMSecs(180000).toString(QStringLiteral("HH:mm"));
  const QString text = notices.last().at(0).toString();
  EXPECT_TRUE(text == QStringLiteral("GOP 를 바꾸지 못했습니다 — 카메라 잠김 · 풀림 예상 ") + before ||
              text == QStringLiteral("GOP 를 바꾸지 못했습니다 — 카메라 잠김 · 풀림 예상 ") + after)
      << text.toStdString();
  EXPECT_EQ(wiz_->recommendation(QStringLiteral("gop")), QStringLiteral("todo"));  // 적용 안 됨 — 다시 누를 수 있다
  EXPECT_EQ(http_.requests("POST", "/api/v1/discovery/encoder").size(), 1);
}
