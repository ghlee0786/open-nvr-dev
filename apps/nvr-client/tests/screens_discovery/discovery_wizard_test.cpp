// 카메라 추가 마법사(S8 → S9) 시험 — 가짜 REST 로 요소 ID · 자동 검색(폴링 · 등록됨 숨기기) · 서버 준비 중 · 권한 없음 ·
// 직접 입력(응답 없음) · IP 범위 · 기능 조사(인증 실패 → 다시 조사) · 프로파일 고르기 · 권고 · 등록 본문 · 배치만 ·
// 다음 단계 의도 · 설치(설정 페이지 · camera.add · Ctrl+Shift+D)를 본다.
#include <QAbstractButton>
#include <QAction>
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QSignalSpy>
#include <QStandardItemModel>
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
    http_.route("POST", "/api/v1/discovery/probe", [](const FakeHttpServer::Request& r) {
      const json in = r.json();
      if (in.value("host", "") == "10.0.60.9") return Response::error(500, "internal", "연결 실패");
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
  std::unique_ptr<DiscoveryWizard> wiz_;
};

}  // namespace

// 화면 요소는 와이어프레임 요소 ID 로 찾을 수 있고, 서버에 없는 것은 서버 준비 중으로 보인다.
TEST_F(DiscoveryWizardTest, ElementIds) {
  for (const char* id : {"S8", "S8-01", "S8-02", "S8-02-auto", "S8-02-range", "S8-02-manual", "S8-02-scan", "S8-02-status",
                         "S8-03", "S8-04", "S8-04-state", "S8-04-hide", "S8-04-all", "S8-06", "S8-06-user", "S8-06-password",
                         "S8-06-basic", "S8-next", "S8-cancel", "S8-close", "S9", "S9-01", "S9-01-reprobe", "S9-02", "S9-03",
                         "S9-03-table", "S9-03-third", "S9-03-third-none", "S9-04", "S9-04-gop", "S9-04-time", "S9-05", "S9-06",
                         "S9-back", "S9-next", "S8-04-empty"})
    EXPECT_NE(find(QString::fromLatin1(id)), nullptr) << id;
  for (const char* id : {"S8-03", "S9-04-gop-apply", "S9-04-time-apply"})
    EXPECT_EQ(find(QString::fromLatin1(id))->property("screenState").toString(), QStringLiteral("server_pending")) << id;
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
  find<QAbstractButton>("S8-04-empty-secondary")->click();
  EXPECT_EQ(wiz_->mode(), DiscoveryWizard::Mode::Manual);
  EXPECT_TRUE(find("S8-02-host")->isVisibleTo(wiz_.get()));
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
  find<QAbstractButton>("S9-02-retry")->click();
  EXPECT_TRUE(waitFor([&] { return http_.requests("POST", "/api/v1/discovery/probe").size() == 2; }));
  ASSERT_TRUE(waitFor([&] { return !probing(); }));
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
  EXPECT_EQ(http_.requests("POST", "/api/v1/discovery/probe").size(), 2);  // 자동 재시도 없음
  EXPECT_TRUE(find("S9-02")->isVisibleTo(wiz_.get()));
  EXPECT_EQ(find<QLabel>("S9-02-chip")->text(), QStringLiteral("401 · 1회 · 재시도 멈춤"));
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
  EXPECT_EQ(find<QLabel>("S9-04-gop-text")->text(), QStringLiteral("40 (4.0초) 그대로"));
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
