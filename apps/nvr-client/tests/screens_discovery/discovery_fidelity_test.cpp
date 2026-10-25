// 카메라 추가 마법사(S8 · S9) 와이어프레임 대조 — 캔버스(Discovery.dc.html · Probe.dc.html)와 같은 가짜 데이터로 1440×900 에
// AppBar(설정 작업 공간 — 카메라 추가는 설정 페이지) + 마법사를 띄워 상태 보기마다(결과 · 검색 중 · 0대 · 망 다름 /
// 인증 실패 · 진행 중 · 잠금) 화면 글을 단언한다.
// NVR_TEST_GRAB_DIR=<폴더> 면 상태마다 PNG 를 남긴다(scripts/e2e-compare.ps1 -Client 로 캔버스와 나란히 본다).
// 캔버스끼리 데이터가 다른 곳(S8 위치 '주차장' ↔ S9 '주차', S8 모델 'DS-2CD2387G2-LU' ↔ S9 'DS-2CD2387')은 보드마다 그 보드의
// 값을 쓴다 — S9 대조는 S9 캔버스 값으로 검색 결과를 만든다.
#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QStandardItemModel>
#include <QTest>
#include <QVBoxLayout>
#include <gtest/gtest.h>

#include "net/rest_client.h"
#include "screens/discovery/discovery_widgets.h"
#include "screens/discovery/discovery_wizard.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/kit/screen_state.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::discovery;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;

namespace {

constexpr int kW = 1440, kH = 900;
constexpr int kStatusCol = kStepCount + 1;

json scope(const char* kind, const char* value) { return std::string("onvif://www.onvif.org/") + kind + "/" + value; }

// 캔버스 Discovery 의 줄(a … h · 등록됨 r1 · r2). 응답 없음(i)은 직접 입력으로 더한다.
json device(const char* ip, int port, const char* epr, const char* vendor, const char* model, const char* mac,
            json profiles, json scopes) {
  const std::string addr = std::string("http://") + ip + (port == 80 ? "" : ":" + std::to_string(port)) + "/onvif/device_service";
  return {{"ip", ip},         {"endpoint_ref", epr}, {"xaddrs", json::array({addr})}, {"vendor", vendor}, {"hardware", model},
          {"mac", mac},       {"profiles", profiles}, {"scopes", scopes}, {"camera_id", ""}};
}

json scanDevices() {
  json list = json::array(
      {device("10.0.30.13", 80, "urn:uuid:a", "Hanwha Vision", "XNO-8082R", "00:09:18:6A:22:41", {"S", "T", "G", "M"},
              {scope("location", "주차장"), scope("name", "XNO-8082R")}),
       device("10.0.30.14", 80, "urn:uuid:b", "Hanwha Vision", "XNO-8082R", "00:09:18:6A:22:52", {"S", "T", "G", "M"},
              json::array({scope("location", "주차장")})),
       device("10.0.40.12", 8080, "urn:uuid:c", "Hikvision", "DS-2CD2387G2-LU", "BC:9B:5E:11:0A:7C", {"S", "T", "G"},
              {scope("name", "HIKVISION"), scope("location", "city")}),
       device("10.0.40.13", 80, "urn:uuid:d", "Axis", "P3268-LVE", "B8:A4:4F:9C:31:02", {"S", "T", "G", "M"},
              {scope("location", "후문"), scope("name", "AXIS P3268")}),
       device("10.0.50.21", 80, "urn:uuid:e", "Dahua", "IPC-HFW5442E", "3C:E3:6B:20:44:19", {"S", "T"}, json::array({scope("name", "IPC")})),
       device("10.0.50.22", 80, "urn:uuid:f", "Dahua", "IPC-HDBW3441R", "3C:E3:6B:20:44:5A", {"S", "T"}, json::array({scope("name", "IPC")})),
       device("10.0.50.40", 80, "urn:uuid:g", "Generic", "IPCAM-H265", "00:12:41:88:07:30", json::array({"S"}), json::array()),
       device("10.0.60.2", 80, "urn:uuid:h", "Hanwha Vision", "PNM-C34404RQPZ", "00:09:18:71:0C:11", {"S", "T", "M"},
              json::array({scope("location", "외곽")})),
       device("10.0.20.11", 80, "urn:uuid:r1", "Hanwha Vision", "XND-6080R", "00:09:18:5F:10:03", {"S", "T", "G"},
              json::array({scope("location", "1층 로비")})),
       device("10.0.10.21", 80, "urn:uuid:r2", "Axis", "Q6135-LE", "B8:A4:4F:70:2A:91", {"S", "T"}, json::array({scope("location", "정문")}))});
  list[2]["default_password"] = true;  // 캔버스 "⚠ 기본 비밀번호 의심"(서버가 제조사 기본 계정 응답을 알리면)
  return list;
}

// 캔버스 단계 글자: o 성공 · x 실패 · n 해당 없음 · w 일부 · p 진행 중 · q 대기. ms 는 캔버스 칸 아래 값(0 = 비움).
json steps(const std::string& codes, std::initializer_list<int> ms = {}, const std::string& fail_error = {}) {
  json s = json::array();
  for (int i = 0; i < static_cast<int>(codes.size()); ++i) {
    const char c = codes[i];
    json st = {{"step", i + 1},
               {"status", c == 'o'   ? "ok"
                          : c == 'x' ? "failed"
                          : c == 'n' ? "skipped"
                          : c == 'w' ? "partial"
                          : c == 'p' ? "running"
                                     : "pending"}};
    if (c == 'x' && !fail_error.empty()) st["error"] = fail_error;
    s.push_back(st);
  }
  int i = 0;
  for (int v : ms) {
    if (i < static_cast<int>(s.size()) && v > 0 && s[i]["status"] != "failed") s[i]["ms"] = v;
    ++i;
  }
  return s;
}

json mediaProfile(const char* token, const char* codec, int w, int h, int fps, int kbps, int gov, const char* rc = nullptr) {
  json p = {{"token", token}, {"codec", codec}, {"width", w}, {"height", h}, {"fps", fps}, {"gov", gov}};
  if (kbps > 0) p["bitrate_kbps"] = kbps;
  if (rc) p["rate_control"] = rc;
  return p;
}

json hanwhaProbe(const char* serial, const char* location) {
  return {{"vendor", "Hanwha"},
          {"model", "XNO-8082R"},
          {"firmware", "2.21.00"},
          {"serial", serial},
          {"mac", "00:09:18:6a:22:41"},
          {"onvif_profiles", {"S", "T", "G", "M"}},
          {"capabilities",
           {{"device", {{"scopes", json::array({scope("location", location)})}}},
            {"ptz", {{"supported", false}, {"digital", true}}},
            {"audio", {{"supported", true}, {"sources", json::array({"a1"})}, {"outputs", json::array({"o1"})}}},
            {"io", {{"digital_inputs", json::array({json::object()})}, {"relay_outputs", json::array({json::object()})}}},
            {"events", {{"topics", json::array({"t1", "t2", "t3", "t4", "t5", "t6", "t7", "t8", "t9", "t10", "t11", "t12", "t13", "t14"})},
                        {"analytics", true}}},
            {"metadata", {{"classes", {"human", "vehicle"}}}},
            {"recording", {{"edge_backfill", true}, {"storage_gb", 256}}}}},
          {"media_profiles",
           {mediaProfile("profile1", "h265", 3840, 2160, 20, 6144, 60, "VBR"), mediaProfile("profile2", "h264", 1920, 1080, 20, 3072, 20),
            mediaProfile("profile3", "h264", 640, 360, 15, 768, 15), mediaProfile("profile4", "mjpeg", 640, 360, 5, 0, 0)}},
          {"record_profile", "profile1"},
          {"live_profile", "profile3"},
          {"time_offset_ms", 2400},
          {"date_time_type", "Manual"},  // 캔버스 "+2.4초 · NTP 없음"
          {"probe_state", "ok"},
          {"steps", steps("oooooonooo", {12, 48, 61, 233, 95, 0, 40, 88, 31, 57})}};  // 캔버스 "완료 · 0.7초"
}

// Axis — 캔버스 세 상태 모두 '… 9/10'(진행 중)
json axisProgress() {
  return {{"probe_id", "pd"},
          {"state", "running"},
          {"vendor", "Axis"},
          {"model", "P3268-LVE"},
          {"steps", steps("oooowonopq", {14, 52, 70, 310, 180, 0, 44, 120, 0, 0})}};
}

class DiscoveryFidelity : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "r1"}, {"name", "로비 DomeCam1"}, {"host", "10.0.20.11"}, {"http_port", 80}},
                                              {{"id", "r2"}, {"name", "정문 PTZ-01"}, {"host", "10.0.10.21"}, {"http_port", 80}}}));
    });
    // 캔버스 검색 위치 "서버 NODE-A · eth1 10.0.0.0/16" · "eth2 192.168.10.0/24", NTP 주소 10.0.0.10
    http_.route("GET", "/api/v1/system/nics", [this](const auto&) {
      return Response::json(200, {{"node", "NODE-A"},
                                  {"nics", {{{"name", "eth1"}, {"cidr", "10.0.0.0/16"}, {"address", "10.0.0.10"}},
                                            {{"name", "eth2"}, {"cidr", "192.168.10.0/24"}, {"address", "192.168.10.1"}}}},
                                  {"camera_subnets", subnets_}});
    });
    http_.route("POST", "/api/v1/discovery/scan",
                [](const auto&) { return Response::json(202, {{"scan_id", "s1"}, {"state", "running"}}); });
    http_.route("GET", "/api/v1/discovery/s1", [this](const auto&) {
      if (hold_scan_) {
        // 캔버스 '검색 중' — 지금까지 응답한 4대만(a … d)
        json some = json::array();
        for (size_t i = 0; i < 4 && i < scan_.size(); ++i) some.push_back(scan_[i]);
        return Response::json(200, {{"scan_id", "s1"}, {"state", "running"}, {"devices", some}});
      }
      return Response::json(200, {{"scan_id", "s1"}, {"state", "done"}, {"devices", scan_}});
    });
    http_.route("POST", "/api/v1/discovery/probe", [this](const FakeHttpServer::Request& r) {
      const json in = r.json();
      std::string host = in.value("host", "");
      const std::string url = in.value("onvif_url", "");
      if (host.empty()) host = QUrl(QString::fromStdString(url)).host().toStdString();
      if (host == "10.0.60.9") return Response::error(504, "timeout", "응답 없음");
      if (host == "10.0.50.21") {
        json p = {{"vendor", "Dahua"}, {"model", "IPC-HFW5442E"}, {"mac", "3c:e3:6b:20:44:19"}, {"onvif_profiles", {"S", "T"}},
                  {"time_offset_ms", -420000}, {"probe_state", "ok"}, {"steps", steps("oooooooooo")}};
        return Response::json(200, p);
      }
      if (host == "10.0.60.2") {
        json p = {{"vendor", "Hanwha Vision"}, {"model", "PNM-C34404RQPZ"}, {"mac", "00:09:18:71:0c:11"},
                  {"onvif_profiles", {"S", "T", "M"}}, {"probe_state", "ok"}, {"steps", steps("oooooooooo")},
                  {"capabilities", {{"io", {{"video_sources", {"v1", "v2", "v3", "v4"}}}}}}};
        return Response::json(200, p);
      }
      if (host == "10.0.30.13") return Response::json(200, hanwhaProbe("ZQ7A2001", "주차"));
      if (host == "10.0.30.14") return Response::json(200, hanwhaProbe("ZQ7A2002", "주차"));
      if (host == "10.0.40.13") return Response::json(202, axisProgress());
      if (host == "10.0.40.12") {
        ++hik_posts_;
        // 캔버스 Hikvision: 실패 · 잠김 'oxqqqqqqqq' ms ['9','401'|'423'], 진행 중 'ooopqqqqqq' ms ['9','48','66']
        if (locked_)
          return Response::json(200, {{"probe_state", "failed"},
                                      {"steps", steps("oxqqqqqqqq", {9}, "HTTP 423 Locked")},
                                      {"locked_until", "2026-10-25T14:58:00+09:00"}});
        if (in.value("password", "") != "right")
          return Response::json(200, {{"probe_state", "failed"}, {"steps", steps("oxqqqqqqqq", {9}, "HTTP 401")}});
        return Response::json(202, {{"probe_id", "pc"}, {"state", "running"}, {"steps", steps("ooopqqqqqq", {9, 48, 66})}});
      }
      return Response::json(200, {{"probe_state", "failed"}, {"steps", json::array()}});
    });
    // 진행 작업 — 대조하는 동안 Axis · Hikvision 은 진행 중에 머문다
    http_.route("GET", "/api/v1/discovery/probe/pd", [](const auto&) { return Response::json(200, axisProgress()); });
    http_.route("GET", "/api/v1/discovery/probe/pc", [](const auto&) {
      return Response::json(200, {{"probe_id", "pc"}, {"state", "running"}, {"steps", steps("ooopqqqqqq", {9, 48, 66})}});
    });
    rest_.setBaseUrl(http_.url());
    scan_ = scanDevices();

    host_ = std::make_unique<QWidget>();
    host_->setObjectName(QStringLiteral("fidelityHost"));
    auto* col = new QVBoxLayout(host_.get());
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);
    auto* bar = new ui::AppBar(host_.get());
    bar->setUser(QStringLiteral("admin"));
    bar->setCrumb(QStringLiteral("관제센터 A › 카메라 추가"));
    bar->setWorkspace(Workspace::Settings);  // 카메라 추가는 설정 작업 공간의 페이지(DiscoveryInstall)
    col->addWidget(bar);
    DiscoveryWizard::Deps deps;
    deps.rest = &rest_;
    deps.poll_ms = 10;
    wiz_ = new DiscoveryWizard(deps, host_.get());
    col->addWidget(wiz_, 1);
    host_->resize(kW, kH);
  }

  template <class T = QWidget>
  T* find(const QString& name) const {
    return wiz_->findChild<T*>(name);
  }
  QString phase() const { return find("S8-02-status")->property("scanPhase").toString(); }
  QString status(int row) const { return wiz_->probeRows()->item(row, kStatusCol)->text(); }
  QString summary() const { return find<QLabel>("discoverySummary")->text(); }
  void search() {
    wiz_->startSearch();
    ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("done") || phase() == QLatin1String("idle"); }));
  }
  void manual(const QString& host) {
    wiz_->setMode(DiscoveryWizard::Mode::Manual);
    find<QLineEdit>("S8-02-host")->setText(host);
    find<QLineEdit>("S8-02-port")->setText(QStringLiteral("80"));
    search();
  }
  // 처음 열 때 — NIC 목록을 받은 뒤 자동 검색이 끝나기를 기다린다
  void open() {
    host_->show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(host_.get()));
    ASSERT_TRUE(waitFor([&] { return find("S8-03")->isEnabled() && phase() == QLatin1String("done"); }));
  }
  // 캔버스 '결과' 와 같은 표: 직접 입력으로 조사한 3대(시각 오차 · 멀티 센서 · 응답 없음) + 자동 검색 10대
  void canvasResult() {
    open();
    find<QLineEdit>("S8-06-user")->setText(QStringLiteral("admin"));
    find<QLineEdit>("S8-06-password")->setText(QStringLiteral("xxxxxxxxxx"));  // 캔버스 비밀번호 10자
    manual(QStringLiteral("10.0.50.21"));
    manual(QStringLiteral("10.0.60.2"));
    manual(QStringLiteral("10.0.60.9"));
    wiz_->setMode(DiscoveryWizard::Mode::Auto);
    search();
    for (const char* k : {"urn:uuid:a", "urn:uuid:b", "urn:uuid:c", "urn:uuid:d"}) wiz_->setSelected(QString::fromLatin1(k), true);
    QApplication::processEvents();
  }
  void grab(const char* name) {
    const QString dir = qEnvironmentVariable("NVR_TEST_GRAB_DIR");
    if (dir.isEmpty()) return;
    QDir().mkpath(dir);
    QApplication::processEvents();
    host_->grab().save(QDir(dir).filePath(QString::fromLatin1(name) + QStringLiteral(".png")));
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  json scan_;
  json subnets_ = json::array({"10.0.0.0/16"});
  bool hold_scan_ = false;
  bool locked_ = false;
  int hik_posts_ = 0;
  std::unique_ptr<QWidget> host_;
  DiscoveryWizard* wiz_ = nullptr;
};

}  // namespace

// S8 '결과' — 9 표시 · 등록됨 숨김, 고른 4대, [다음: 기능 조사 · 4대]
TEST_F(DiscoveryFidelity, S8Result) {
  canvasResult();
  EXPECT_EQ(wiz_->results()->rowCount(), 9);
  EXPECT_EQ(find<QLabel>("S8-04-count")->text(), QStringLiteral("9 표시 · 등록됨 숨김"));
  EXPECT_TRUE(find<QCheckBox>("S8-04-hide")->isChecked());
  EXPECT_EQ(wiz_->selectedKeys().size(), 4);
  EXPECT_EQ(find<QAbstractButton>("S8-next")->text(), QStringLiteral("다음: 기능 조사 · 4대"));
  EXPECT_EQ(find<QComboBox>("S8-03")->currentText(), QStringLiteral("서버 NODE-A · eth1 10.0.0.0/16"));
  EXPECT_EQ(wiz_->results()->item(2, 7)->text(), QStringLiteral("기본 비밀번호 의심"));
  grab("discovery-result");
}

// S8 '검색 중' — 서버가 아직 done 을 주지 않는 동안
TEST_F(DiscoveryFidelity, S8Scanning) {
  canvasResult();
  hold_scan_ = true;
  wiz_->startSearch();
  ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("running"); }));
  // 응답한 카메라가 검색 중에도 표에 쌓인다(캔버스 '수집 중 · 4')
  ASSERT_TRUE(waitFor([&] { return wiz_->results()->rowCount() == 4; }));
  EXPECT_EQ(find<QLabel>("S8-04-count")->text(), QStringLiteral("수집 중 · 4"));
  EXPECT_EQ(find<QLabel>("S8-06-count")->text(), QStringLiteral("· 선택 0대"));
  EXPECT_TRUE(find("S8-02-stop")->isVisibleTo(wiz_));
  EXPECT_TRUE(find("S8-04-wait")->isVisibleTo(wiz_));
  EXPECT_FALSE(find("S8-next")->isEnabled());
  grab("discovery-scan");
  wiz_->stopSearch();
}

// S8 '0대' — 응답이 없을 때(고른 NIC 이 카메라 대역에 닿는다 — 망 다름 아님)
TEST_F(DiscoveryFidelity, S8Empty) {
  scan_ = json::array();
  open();
  find<QLineEdit>("S8-06-user")->setText(QStringLiteral("admin"));  // 캔버스는 계정이 채워져 있다
  find<QLineEdit>("S8-06-password")->setText(QStringLiteral("xxxxxxxxxx"));
  EXPECT_EQ(wiz_->results()->rowCount(), 0);
  EXPECT_TRUE(find("S8-04-empty")->isVisibleTo(wiz_));
  EXPECT_NE(qobject_cast<EmptySearchIcon*>(find("S8-04-empty-icon")), nullptr);
  EXPECT_EQ(find<QLabel>("S8-04-empty-title")->text(), QStringLiteral("응답한 카메라가 없습니다"));
  EXPECT_EQ(find<QLabel>("S8-04-empty-sub")->text(), QStringLiteral("서버 NODE-A · eth1 10.0.0.0/16 · 3.0초"));
  EXPECT_EQ(find<QAbstractButton>("S8-04-empty-primary")->text(), QStringLiteral("IP 범위로 검색"));
  EXPECT_EQ(find<QAbstractButton>("S8-04-empty-secondary")->text(), QStringLiteral("직접 입력"));
  EXPECT_EQ(find<QLabel>("S8-02-status-word")->text(), QStringLiteral("응답 0"));
  EXPECT_EQ(find<QLabel>("S8-02-status")->text(), QStringLiteral("3.0초"));
  EXPECT_FALSE(find("S8-03-net")->isVisibleTo(wiz_));
  EXPECT_FALSE(find("S8-04-head")->isVisibleTo(wiz_));
  grab("discovery-empty");
}

// S8 '망 다름' — 카메라 대역 192.168.10.0/24 가 고른 eth1 에 닿지 않는다(DCLogic view = 'net')
TEST_F(DiscoveryFidelity, S8NetMismatch) {
  scan_ = json::array();
  subnets_ = json::array({"10.0.0.0/16", "192.168.10.0/24"});
  open();
  find<QLineEdit>("S8-06-user")->setText(QStringLiteral("admin"));
  find<QLineEdit>("S8-06-password")->setText(QStringLiteral("xxxxxxxxxx"));
  EXPECT_EQ(find<QLabel>("S8-02-status-word")->text(), QStringLiteral("응답 0"));
  EXPECT_EQ(find<QLabel>("S8-02-status")->text(), QStringLiteral("망 다름"));
  EXPECT_TRUE(find("S8-03-net")->isVisibleTo(wiz_));
  EXPECT_EQ(find<QLabel>("S8-03-net-text")->text(), QStringLiteral("eth1 10.0.0.0/16 · 대상 192.168.10.0/24"));
  EXPECT_EQ(find<QAbstractButton>("S8-03-net-switch")->text(), QStringLiteral("eth2 로 다시 검색"));
  EXPECT_EQ(find<QLabel>("S8-04-empty-title")->text(), QStringLiteral("이 대역에서 응답 없음"));
  EXPECT_EQ(find<QLabel>("S8-04-empty-sub")->text(), QStringLiteral("대상 192.168.10.0/24 · eth1 에서 닿지 않음"));
  grab("discovery-net");
}

// S9 '인증 실패'(캔버스 기본) → 다시 조사 '진행 중' → '잠금'. Axis 는 세 상태 모두 진행 중('… 9/10').
TEST_F(DiscoveryFidelity, S9Views) {
  // S9 캔버스의 이름 — 같은 기종 둘은 "주차 XNO-8082R", Hikvision 모델 "DS-2CD2387"
  scan_[0]["scopes"] = json::array({scope("location", "주차"), scope("name", "XNO-8082R")});
  scan_[1]["scopes"] = json::array({scope("location", "주차")});
  scan_[2]["hardware"] = "DS-2CD2387";
  canvasResult();
  wiz_->goProbe();
  ASSERT_EQ(wiz_->step(), DiscoveryWizard::Step::Probe);
  // 인증 실패: Hanwha 둘 완료 · Hikvision 401 두 번(자동 재시도 1회) · Axis 진행 중 9/10
  ASSERT_TRUE(waitFor([&] { return status(2) == QStringLiteral("인증 실패") && status(3) == QStringLiteral("9/10") &&
                                   status(0).startsWith(QStringLiteral("완료")) && status(1).startsWith(QStringLiteral("완료")); }));
  wiz_->setCurrentTarget(0);
  EXPECT_EQ(hik_posts_, 2);
  EXPECT_EQ(wiz_->probeRows()->item(0, 0)->text(), QStringLiteral("주차 XNO-8082R"));
  EXPECT_EQ(wiz_->probeRows()->item(2, 0)->text(), QStringLiteral("Hikvision DS-2CD2387"));
  EXPECT_EQ(wiz_->probeRows()->item(3, 0)->text(), QStringLiteral("Axis P3268-LVE"));
  EXPECT_EQ(status(0), QStringLiteral("완료 · 0.7초"));
  EXPECT_EQ(wiz_->probeRows()->item(2, 1)->data(kSubRole).toString(), QStringLiteral("9"));
  EXPECT_EQ(wiz_->probeRows()->item(2, 2)->data(kSubRole).toString(), QStringLiteral("401"));
  EXPECT_EQ(summary(), QStringLiteral("4대 중 2대 완료 · 1대 진행 중 · 1대 인증 실패"));
  EXPECT_TRUE(find("S9-02")->isVisibleTo(wiz_));
  EXPECT_EQ(find<QLabel>("S9-02-chip")->text(), QStringLiteral("401 · 2회 · 재시도 멈춤"));
  EXPECT_EQ(find<QLabel>("S9-note")->text(), QStringLiteral("인증 안 된 1대는 배치만 진행"));
  EXPECT_EQ(wiz_->profileRows()->item(0, 4)->text(), QStringLiteral("6,144 kbps VBR"));
  EXPECT_EQ(find<QAbstractButton>("S9-04-time-apply")->text(), QStringLiteral("NTP 를 서버 10.0.0.10 으로"));
  EXPECT_TRUE(find("S9-04-gop-apply")->isEnabled());
  EXPECT_TRUE(find("S9-04-time-apply")->isEnabled());
  QStringList feats;
  for (auto* l : find("S9-05-list")->findChildren<QLabel*>(QStringLiteral("S9-05-value"))) feats << l->text();
  EXPECT_TRUE(feats.contains(QStringLiteral("없음 · 디지털만")));
  EXPECT_TRUE(feats.contains(QStringLiteral("입력 1 · 출력 1 · 녹음 잠금")));
  EXPECT_TRUE(feats.contains(QStringLiteral("백필 가능 · SD 256GB")));
  EXPECT_TRUE(feats.contains(QStringLiteral("사람 · 차량 분류")));
  grab("probe-fail");

  // 다시 조사(올바른 계정) — Hikvision 진행 중 '… 4/10'
  find<QLineEdit>("S9-02-password")->setText(QStringLiteral("right"));
  find<QAbstractButton>("S9-02-retry")->click();
  ASSERT_TRUE(waitFor([&] { return status(2) == QStringLiteral("4/10"); }));
  EXPECT_EQ(status(3), QStringLiteral("9/10"));
  EXPECT_EQ(summary(), QStringLiteral("2대 완료 · 2대 진행 중"));
  EXPECT_FALSE(find("S9-02")->isVisibleTo(wiz_));
  EXPECT_EQ(wiz_->probeRows()->item(2, 4)->data(kIconRole).toString(), QStringLiteral("circle-notch"));
  EXPECT_EQ(wiz_->probeRows()->item(2, 3)->data(kSubRole).toString(), QStringLiteral("66"));
  // 진행 폴링이 이어져도 고른 카메라(Hanwha)의 기능 요약은 그대로 보인다(폴링마다 다시 만들지 않는다)
  const auto polled = http_.requests("GET", "/api/v1/discovery/probe/pc").size();
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/discovery/probe/pc").size() >= polled + 3; }));
  const auto values = find("S9-05-list")->findChildren<QLabel*>(QStringLiteral("S9-05-value"));
  ASSERT_EQ(values.size(), 9);
  for (auto* l : values) EXPECT_TRUE(l->isVisibleTo(wiz_)) << l->text().toStdString();
  grab("probe-ok");

  // 잠금 — 카메라가 로그인을 잠갔다
  locked_ = true;
  wiz_->reprobe(2);
  ASSERT_TRUE(waitFor([&] { return status(2) == QStringLiteral("잠김"); }));
  wiz_->setCurrentTarget(0);
  EXPECT_EQ(status(3), QStringLiteral("9/10"));
  EXPECT_EQ(summary(), QStringLiteral("4대 중 2대 완료 · 1대 진행 중 · 1대 잠김"));
  EXPECT_EQ(wiz_->probeRows()->item(2, kStatusCol)->data(kIconRole).toString(), QStringLiteral("x-circle-fill"));
  EXPECT_EQ(wiz_->probeRows()->item(2, 2)->data(kSubRole).toString(), QStringLiteral("423"));
  EXPECT_EQ(find("S9-02")->property("authState").toString(), QStringLiteral("locked"));
  EXPECT_TRUE(find<QLabel>("S9-02-chip")->text().startsWith(QStringLiteral("풀림 예상 ")));
  grab("probe-locked");
}
