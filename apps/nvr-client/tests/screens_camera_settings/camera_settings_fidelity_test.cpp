// 와이어프레임 대조용 화면 grab — 주 창(1440×900, offscreen)에 설정 › 카메라 설정 · PTZ · 마스킹을 가짜 서버 데이터로 띄워
// 캔버스(CameraSettings.dc.html · Privacy.dc.html)의 처음 상태와 같게 맞춘 뒤 PNG 로 남긴다.
// NVR_FIDELITY_DIR 가 있을 때만 파일을 쓴다(없으면 그리기만 확인). 비교는 scripts/e2e-compare.ps1 -Board S10 -Client <png>.
#include <QAbstractButton>
#include <QDir>
#include <QImage>
#include <QLabel>
#include <QPixmap>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "screens/camera_settings/camera_settings_page.h"
#include "screens/camera_settings/mask_canvas.h"
#include "screens/camera_settings/privacy_page.h"
#include "screens/camera_settings/schedule_grid.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::camera_settings;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;

namespace {

json profile(const char* token, const char* codec, int w, int h, double fps, int kbps, int gov) {
  return {{"token", token}, {"codec", codec}, {"width", w}, {"height", h}, {"fps", fps}, {"bitrate_kbps", kbps}, {"gov", gov}};
}

// 캔버스의 기준 스케줄: 평일 07~20 연속 · 03~05 안 함 · 그 밖 이벤트, 주말 이벤트
json baseWeek() {
  json week = json::array();
  for (int d = 0; d < 7; ++d) {
    std::string row;
    for (int h = 0; h < 24; ++h) {
      const bool we = d >= 5;
      char k = we ? 'e' : (h >= 7 && h < 20 ? 'c' : 'e');
      if (!we && h >= 3 && h < 5) k = '-';
      row += k;
    }
    week.push_back(row);
  }
  return week;
}

json gateCamera(const char* id, const char* name) {
  return {{"id", id},
          {"name", name},
          {"host", "192.168.10.21"},
          {"http_port", 80},
          {"username", "admin"},
          {"model", "XNP-6400"},
          {"serial", "ZK3R6A21"},
          {"rtsp_transport", "tcp"},
          {"record_profile", "profile1"},
          {"live_profile", "profile3"},
          {"allow_basic_auth", false},
          {"site_type", "public"},
          {"audio_policy", "disabled"},
          {"region_id", "r-gate"},
          {"media_profiles",
           {profile("profile1", "H.265", 2560, 1440, 20, 4096, 20), profile("profile3", "H.264", 640, 360, 15, 768, 15)}},
          {"groups", {"g1"}},
          {"capabilities",
           {{"ptz",
             {{"supported", true},
              {"presets", {{{"token", "1"}, {"name", "정문 전경"}}, {{"token", "2"}, {"name", "차단기"}}, {{"token", "3"}, {"name", "경비실 출입구"}}}}}}}},
          {"privacy_masks",
           {{"masks",
             {{{"id", "m1"}, {"name", "마스크 1 · 인접 주택 창문"}, {"kind", "rect"},
               {"points", {{0.015, 0.04}, {0.17, 0.04}, {0.17, 0.29}, {0.015, 0.29}}}},
              {{"id", "m2"}, {"name", "마스크 2 · 경비실 내부"}, {"kind", "polygon"},
               {"points", {{0.82, 0.28}, {0.98, 0.28}, {0.98, 0.64}, {0.82, 0.64}}}}}},
            {"scopes", {{"live", true}, {"playback", true}, {"export", true}}},
            {"burn_in", false},
            {"live_unmask", false},
            {"resolution_review", {{"from", "2560×1440"}, {"to", "1920×1080"}}}}},
          {"ptz_limits", {{"pan", {-60, 75}}, {"tilt", {-60, -5}}, {"home_return_s", 120}, {"presets", nullptr}}},
          {"recording",
           {{"mode", "schedule"},
            {"schedule", {{"tz", "Asia/Seoul"}, {"week", baseWeek()}}},
            {"segment_seconds", 4},
            {"pre_event_s", 5},
            {"post_event_s", 10},
            {"retention_days", 30},
            {"cipher_suite", "ARIA256-GCM"},
            {"dual_record", true},
            {"event_storage", "archive-01"}}}};
}

class CameraSettingsFidelity : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    cams_["cam-0007"] = gateCamera("cam-0007", "정문 PTZ-01");
    cams_["cam-0011"] = gateCamera("cam-0011", "BulletCam1");
    cams_["cam-0012"] = gateCamera("cam-0012", "로비 DomeCam1");
    http_.route("GET", "/api/v1/cameras", [this](const auto&) {
      return Response::json(200, json::array({cams_["cam-0007"], cams_["cam-0011"], cams_["cam-0012"]}));
    });
    for (const auto& [id, cam] : cams_) {
      const std::string sid = id;
      http_.route("GET", QStringLiteral("/api/v1/cameras/%1").arg(QString::fromStdString(sid)),
                  [this, sid](const auto&) { return Response::json(200, cams_[sid]); });
    }
    http_.route("GET", "/api/v1/groups/g1", [](const auto&) {
      return Response::json(200, {{"id", "g1"}, {"name", "Group1"}, {"members", {"cam-0007", "cam-0011", "cam-0012"}}});
    });
    http_.route("GET", "/api/v1/cameras/cam-0007/diagnostics", [](const auto&) {
      return Response::json(200, {{"channels", {{"record", {{"state", "streaming"}, {"stats", {{"bitrate_kbps", 4000.0}}}}}}}});
    });
    http_.route("GET", "/api/v1/storage/event-targets", [](const auto&) {
      return Response::json(200, json::array({{{"id", "archive-01"}, {"kind", "remote"}, {"name", "archive-01"}, {"address", "10.0.0.30"},
                                               {"pending", 37}, {"state", "retrying"}},
                                              {{"id", "evt-local-1"}, {"kind", "local"}, {"name", "E:\\events"}},
                                              {{"id", "none"}, {"kind", "none"}}}));
    });
    http_.route("GET", "/api/v1/regions", [](const auto&) {
      return Response::json(200, json::array({{{"id", "r-main"}, {"name", "본관동"}, {"parent_id", nullptr}},
                                              {{"id", "r-gate"}, {"name", "정문"}, {"parent_id", "r-main"}}}));
    });
    http_.route(
        "GET", "/api/v1/audit",
        [](const auto&) {
          return Response::json(200, json::array({{{"ts_us", 1761113400000000LL}, {"username", "lee.security"}, {"action", "unmask"}}}));
        },
        true);
    rest_.setBaseUrl(http_.url());
    window_.resize(1440, 900);
    screens::installCameraSettings({nullptr, &rest_, nullptr, nullptr, &registry_, &window_, nullptr, nullptr, &host_});
    window_.show();
  }

  void save(const char* name) {
    QApplication::processEvents();
    const QImage img = window_.grab().toImage();
    ASSERT_FALSE(img.isNull());
    const QString dir = qEnvironmentVariable("NVR_FIDELITY_DIR");
    if (dir.isEmpty()) return;
    QDir().mkpath(dir);
    EXPECT_TRUE(img.save(QDir(dir).filePath(QString::fromLatin1(name))));
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  std::map<std::string, json> cams_;
  ui::MainWindow window_;
  actions::ActionRegistry registry_;
  screens::ScreenHost host_{&window_, &registry_};
};

}  // namespace

TEST_F(CameraSettingsFidelity, GrabS10) {
  host_.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("camera")}});
  auto* page = qobject_cast<CameraSettingsPage*>(window_.settingsPage(QStringLiteral("camera")));
  ASSERT_NE(page, nullptr);
  ASSERT_TRUE(waitFor([&] { return page->base().contains("id"); }));
  ASSERT_TRUE(waitFor([&] { return page->findChild<QLabel*>(QStringLiteral("S10-09-node"))->text().startsWith(QStringLiteral("43.2")); }));
  // 캔버스 처음 상태: 세그먼트 6초(기준 4) · 토요일 09~18 연속으로 칠함 → 저장 안 됨 2
  QTest::mouseClick(find<QAbstractButton>(page, QStringLiteral("S10-05-p6")), Qt::LeftButton);
  auto* grid = find<ScheduleGrid>(page, QStringLiteral("S10-04-grid"));
  for (int h = 9; h < 18; ++h) QTest::mouseClick(grid, Qt::LeftButton, {}, grid->cellCenter(5, h));
  EXPECT_EQ(page->dirtyCount(), 2);
  ASSERT_TRUE(waitFor([&] { return page->findChild<QLabel*>(QStringLiteral("S10-path"))->text().contains(QStringLiteral("정문")); }));
  save("s10-camera.png");
  // 보안 · 계정 묶음(Basic 허용 켬)
  QTest::mouseClick(find<QAbstractButton>(page, QStringLiteral("S10-nav-sec")), Qt::LeftButton);
  QTest::mouseClick(find<QAbstractButton>(page, QStringLiteral("S10-sec-basic")), Qt::LeftButton);
  save("s10-camera-sec.png");
}

TEST_F(CameraSettingsFidelity, GrabS22) {
  host_.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("privacy")}});
  auto* page = qobject_cast<PrivacyPage*>(window_.settingsPage(QStringLiteral("privacy")));
  ASSERT_NE(page, nullptr);
  ASSERT_TRUE(waitFor([&] { return find<ui::kit::ScreenState>(page, QStringLiteral("S22-state"))->state() == ui::kit::ScreenState::State::Ready; }));
  QTest::mouseClick(find<QAbstractButton>(page, QStringLiteral("S22-01-rect")), Qt::LeftButton);
  page->canvas()->select(QStringLiteral("m1"));
  ASSERT_TRUE(waitFor([&] { return page->findChild<QLabel*>(QStringLiteral("S22-03-recent"))->text().endsWith(QStringLiteral("lee.security")); }));
  save("s22-privacy.png");
}
