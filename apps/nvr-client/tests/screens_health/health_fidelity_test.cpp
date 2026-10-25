// 와이어프레임 대조용 — S7 스트림 진단 · S18 시스템 상태를 캔버스와 같은 가짜 데이터로 1440×900(AppBar 72 포함)에 띄운다.
// 늘 그려 보고(요소가 있는지 · S18-04 표 줄이 겹치지 않는지), NVR_TEST_GRAB_DIR=<폴더> 가 있으면 PNG 로 남긴다 —
// scripts/e2e-compare.ps1 -Board Diagnostics · Health 의 -Client(캔버스 상태는 -State, 아래 괄호).
//   S7: diagnostics.png(연결) · diagnostics-apply.png(권고 확인 단계 — {"apply":true}) · diagnostics-latency.png(지연 — {"tab":"lat"})
//       · diagnostics-latency-empty.png(열린 타일 없음) · diagnostics-closed.png(라이브 닫힘 — {"ch":"live"})
//   S18: health.png(현재) · health-ntp.png(openNtp — {"ntp":true}) · health-preview-crypto.png("암호 ERROR") ·
//        health-preview-crypto-fail.png(runReinit — {"view":"crypto","reinit":"fail"}) · health-preview-stale.png("서버 끊김") ·
//        health-crypto.png(서버가 준 암호 ERROR) · health-stale.png(실제 서버 끊김)
#include <algorithm>

#include <QAbstractButton>
#include <QApplication>
#include <QLabel>
#include <QDateTime>
#include <QTest>
#include <QVBoxLayout>
#include <gtest/gtest.h>

#include "net/rest_client.h"
#include "screens/health/diagnostics_page.h"
#include "screens/health/health_page.h"
#include "screens/health/health_widgets.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/kit/screen_state.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::health;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));

qint64 at(int h, int mi, int s, int ms = 0) {
  return QDateTime(QDate(2026, 10, 23), QTime(h, mi, s, ms), kSeoul).toMSecsSinceEpoch() * 1000;
}

json st(const char* name, qint64 t, bool ok = true, bool skipped = false, const char* detail = "") {
  return {{"stage", name}, {"t_ms", t}, {"ok", ok}, {"skipped", skipped}, {"detail", detail}};
}

// 캔버스 S7 의 시도 #1 · #2 · #9 · #10 · #11 · #12
json canvasDiagnostics(const char* live_state = "idle") {
  json attempts = json::array();
  attempts.push_back({{"attempt", 1}, {"started_us", at(9, 0, 1, 4)}, {"ok", true},
                      {"stages", json::array({st("RESOLVE", 1), st("TCP_CONNECT", 4), st("OPTIONS", 16), st("DESCRIBE", 34, true, false, "401"),
                                              st("AUTH", 56, true, false, "Digest"), st("SETUP", 71, true, false, "video"),
                                              st("SETUP", 85, true, false, "audio"), st("PLAY", 101), st("FIRST_RTP", 131),
                                              st("FIRST_KEYFRAME", 771), st("STREAMING", 771)})}});
  attempts.push_back({{"attempt", 2}, {"started_us", at(9, 0, 3, 118)}, {"ok", true},
                      {"stages", json::array({st("TCP_CONNECT", 3), st("OPTIONS", 3, true, true), st("AUTH", 40, true, false, "nonce 만료 → 401 한 번 더"),
                                              st("SETUP", 60), st("PLAY", 75), st("FIRST_RTP", 103), st("FIRST_KEYFRAME", 533),
                                              st("STREAMING", 533)})}});
  attempts.push_back({{"attempt", 9}, {"started_us", at(14, 20, 2, 0)}, {"ok", true},
                      {"stages", json::array({st("TCP_CONNECT", 3), st("OPTIONS", 3, true, true), st("AUTH", 22), st("SETUP", 38),
                                              st("PLAY", 53), st("FIRST_RTP", 81), st("FIRST_KEYFRAME", 491), st("STREAMING", 491),
                                              st("FAILED", 707640, false, false, "RTP 5초 무수신 → 세션 종료")})}});
  attempts.push_back({{"attempt", 10}, {"started_us", at(14, 31, 54, 701)}, {"ok", false},
                      {"stages", json::array({st("TCP_CONNECT", 2000, false), st("FAILED", 2000, false, false, "시간 초과 2초")})}});
  attempts.push_back({{"attempt", 11}, {"started_us", at(14, 31, 56, 770)}, {"ok", false},
                      {"stages", json::array({st("TCP_CONNECT", 12, false), st("FAILED", 12, false, false, "연결 거부 · 카메라 재부팅 중")})}});
  attempts.push_back({{"attempt", 12}, {"started_us", at(14, 31, 57, 812)}, {"ok", true},
                      {"stages", json::array({st("RESOLVE", 0, true, true), st("TCP_CONNECT", 3), st("OPTIONS", 3, true, true),
                                              st("DESCRIBE", 3, true, true, "401"), st("AUTH", 22, true, false, "선제 인증"),
                                              st("SETUP", 38, true, false, "v+a 파이프"), st("SETUP", 38, true, true, "audio"),
                                              st("PLAY", 53), st("FIRST_RTP", 81), st("FIRST_KEYFRAME", 491), st("STREAMING", 491)})}});
  return {{"camera_id", "ptz01"},
          {"channels",
           {{"record",
             {{"state", "streaming"},
              {"attempts", attempts},
              {"stats",
               {{"bitrate_kbps", 4100.0}, {"fps", 20.0}, {"lost", 0}, {"jitter_ms", 0.4}, {"clock_skew_ms", 2400},
                {"gop_ms", 2000}, {"gov_length", 40}, {"codec", "H.265"}}}}},
            {"live", {{"state", live_state}, {"attempts", json::array()}, {"stats", {{"bitrate_kbps", 0}, {"fps", 0}}}}}}}};
}

struct Cam {
  const char* id;
  const char* name;
};
const Cam kCams[] = {{"dome8", "지하 DomeCam8"},   {"bullet9", "후문 BulletCam9"}, {"dome1", "로비 DomeCam1"},
                     {"bullet7", "주차 BulletCam7"}, {"dome10", "후문 DomeCam10"}, {"bullet1", "BulletCam1"},
                     {"bullet5", "별관 BulletCam5"}, {"dome4", "별관 DomeCam4"},   {"ptz01", "정문 PTZ-01"},
                     {"bullet6", "주차 BulletCam6"}};

class HealthFidelity : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      json a = json::array();
      for (const Cam& c : kCams) a.push_back({{"id", c.id}, {"name", c.name}});
      return Response::json(200, a);
    });
    http_.route("GET", "/api/v1/cameras/", [this](const FakeHttpServer::Request& r) {
      const QString id = r.path.section(QLatin1Char('/'), 4, 4);
      json d = canvasDiagnostics(live_open_ ? "streaming" : "idle");
      d["camera_id"] = id.toStdString();
      // 시계 차이 — 별관 두 대가 크게 어긋나고 정문은 2.4초
      const qint64 skew = id == QLatin1String("bullet5") ? -192'000
                          : id == QLatin1String("dome4") ? 41'000
                          : id == QLatin1String("ptz01") && ptz_late_ ? 2'400
                                                                      : 300;
      d["channels"]["record"]["stats"]["clock_skew_ms"] = skew;
      if (id == QLatin1String("bullet9")) d["channels"]["record"]["state"] = "backoff";
      return Response::json(200, d);
    }, true);
    http_.route("GET", "/api/v1/system/health", [this](const auto&) {
      return Response::json(200, {{"kcrypto_state", crypto_error_ ? "ERROR" : "APPROVED"}, {"cameras", 10}, {"recording", 9}, {"role", "active"},
                                  {"epoch", 4}, {"clock", {{"synced", true}, {"offset_ms", 3}, {"source", "10.0.0.10"}, {"checked_us", now_}}}});
    });
    http_.route("GET", "/api/v1/recordings/timeline", [this](const FakeHttpServer::Request&) {
      constexpr qint64 kH = 3'600'000'000LL;
      const qint64 from = at(15, 0, 0) - 24 * kH;  // 어제 15시 = 첫 칸
      json cams = json::array();
      auto spans = [&](std::initializer_list<std::pair<qint64, qint64>> holes, qint64 end) {
        json s = json::array();
        qint64 cur = from;
        for (auto [b, e] : holes) {
          s.push_back(json::array({cur, b, 1}));
          cur = e;
        }
        s.push_back(json::array({cur, end, 1}));
        return s;
      };
      const qint64 now = now_;
      // 지하 DomeCam8 — 3분 전부터 세그먼트가 닫히지 않음(진행 중)
      cams.push_back({{"id", "dome8"}, {"spans", spans({}, now - 3 * 60'000'000LL - 120'000'000LL)}});
      cams.push_back({{"id", "bullet9"}, {"spans", spans({{from + 11 * kH + 600'000'000LL, from + 11 * kH + 1'200'000'000LL}}, now - 16 * 60'000'000LL)}});
      cams.push_back({{"id", "dome1"}, {"spans", spans({{from + 19 * kH, from + 19 * kH + 780'000'000LL}}, now)}});
      cams.push_back({{"id", "bullet7"}, {"spans", spans({{from + 12 * kH, from + 12 * kH + 41'000'000LL}}, now)}});
      for (const char* id : {"dome10", "bullet1", "bullet5", "dome4", "ptz01", "bullet6"})
        cams.push_back({{"id", id}, {"spans", spans({}, now)}, {"untrusted", json::array({json::array({from + 13 * kH, from + 14 * kH})})}});
      return Response::json(200, {{"cameras", cams}});
    });
    // 캔버스 S18-02 이중화 "A Active · B Standby" · "복제 지연 0.2초 · 증인 정상"
    http_.route("GET", "/api/v1/cluster/status", [this](const auto&) {
      return Response::json(200, {{"node", "NODE-A"}, {"name", "NODE-A"}, {"role", "active"}, {"witness", "10.0.0.5"},
                                  {"replication", {{"lag_ms", 200}}}, {"witness_reach", {{"NODE-A", true}, {"NODE-B", true}}},
                                  {"peers", json::array({{{"node", "NODE-B"}, {"role", "standby"}, {"last_ok_us", now_}}})}});
    });
    rest_.setBaseUrl(http_.url());
  }

  // AppBar(72) + 화면 = 1440×900
  QWidget* frame(QWidget* page, const QString& crumb) {
    auto* root = new QWidget;
    root->setObjectName(QStringLiteral("fidelityRoot"));
    root->setAttribute(Qt::WA_StyledBackground);
    auto* col = new QVBoxLayout(root);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);
    auto* bar = new ui::AppBar(root);
    bar->setCrumb(crumb);
    bar->setUser(QStringLiteral("admin"));
    bar->setWorkspace(Workspace::Settings);
    col->addWidget(bar);
    page->setParent(root);
    col->addWidget(page, 1);
    root->resize(1440, 900);
    root->show();
    EXPECT_TRUE(QTest::qWaitForWindowExposed(root));
    return root;
  }

  // S18-04 시각 오차 표가 겹치지 않고 놓였는지(줄마다 글 높이 이상 · 위에서 아래로 차례) — 흐림 효과 아래에서 줄이 겹친 적이 있다
  static bool timeRowsLaidOut(QWidget* page) {
    auto* box = page->findChild<QWidget*>(QStringLiteral("S18-04-rows"));
    if (!box) return false;
    QList<QWidget*> rows;
    for (QLabel* l : box->findChildren<QLabel*>(QString(), Qt::FindDirectChildrenOnly))
      // 대상 칸만(같은 줄의 오차 칸 "…-offset" 은 빼고)
      if (l->isVisible() && !l->objectName().endsWith(QLatin1String("-offset")) &&
          (l->objectName() == QLatin1String("S18-04-server") || l->objectName().startsWith(QLatin1String("S18-04-row-"))))
        rows << l;
    if (rows.size() < 2) return false;
    std::sort(rows.begin(), rows.end(), [](QWidget* a, QWidget* b) { return a->objectName() < b->objectName(); });
    // 서버 줄이 맨 위, 카메라 줄은 번호 차례
    std::rotate(rows.begin(), std::find_if(rows.begin(), rows.end(), [](QWidget* w) { return w->objectName() == QLatin1String("S18-04-server"); }),
                rows.end());
    for (int i = 0; i < rows.size(); ++i) {
      if (rows[i]->height() < rows[i]->fontMetrics().height()) return false;
      if (i > 0 && rows[i]->geometry().top() <= rows[i - 1]->geometry().bottom()) return false;
    }
    return true;
  }

  void save(QWidget* w, const char* name) {
    QApplication::processEvents();
    const QImage img = w->grab().toImage();
    EXPECT_EQ(img.width() / img.devicePixelRatio(), 1440);
    if (const QString dir = qEnvironmentVariable("NVR_TEST_GRAB_DIR"); !dir.isEmpty())
      img.save(dir + QLatin1Char('/') + QLatin1String(name));
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  bool live_open_ = false, crypto_error_ = false, ptz_late_ = false, lat_open_ = false;
  qint64 now_ = at(14, 32, 5);
};

}  // namespace

TEST_F(HealthFidelity, Diagnostics) {
  ptz_late_ = true;  // 정문 PTZ-01 시계 +2.4초(캔버스)
  DiagnosticsPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  // 지연 보기 — 이 PC 에 정문 PTZ-01 라이브 타일이 열려 있다(통계는 캔버스 10분 값: 20 fps · 1초마다 표본)
  d.lives = [this](const QString& camera) {
    return lat_open_ && camera == QLatin1String("ptz01") ? std::vector<LiveTap>{{camera, nullptr}} : std::vector<LiveTap>{};
  };
  int frames = 0;
  d.latency = [&frames](const LiveTap&) {
    video::LatencyStats s;
    s.samples = 300;
    s.server_samples = 300;
    s.displayed = static_cast<uint64_t>(frames);
    s.server_p50_ms = 1.8;
    s.server_p99_ms = 9.6;
    s.queue_p50_ms = 12;
    s.queue_p99_ms = 58;
    s.decode_p50_ms = 6.2;
    s.decode_p99_ms = 14.1;
    s.present_p50_ms = 7.9;
    s.present_p99_ms = 16.4;
    s.client_p50_ms = 27.0;
    s.client_p99_ms = 81.3;
    s.decoder = QStringLiteral("D3D11VA");
    s.hardware = true;
    s.fps = 20;
    return s;
  };
  d.now = [this] { return now_; };
  auto* page = new DiagnosticsPage(d);
  std::unique_ptr<QWidget> root(frame(page, QStringLiteral("관제센터 A · 설정 › 스트림 진단")));
  page->refreshCameras();
  page->setCamera(QStringLiteral("ptz01"));
  auto* state = page->findChild<ui::kit::ScreenState*>(QStringLiteral("S7-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::Ready && page->camera() == QStringLiteral("ptz01"); }));
  save(root.get(), "diagnostics.png");
  if (auto* apply = page->findChild<QAbstractButton*>(QStringLiteral("S7-04-apply")); apply && apply->isEnabled()) {
    apply->click();
    save(root.get(), "diagnostics-apply.png");
    if (auto* cancel = page->findChild<QAbstractButton*>(QStringLiteral("S7-04-cancel"))) cancel->click();
  }
  // 지연 — 열린 타일이 없으면 빈 상태, 있으면 1분 동안 모은 표본(측정 프레임 1,200)
  page->setView(DiagnosticsPage::View::Latency);
  save(root.get(), "diagnostics-latency-empty.png");
  lat_open_ = true;
  const qint64 start = now_;
  for (int k = 0; k <= 60; ++k) {
    frames = 20 * k;
    now_ = start + k * 1'000'000LL;
    page->refreshLatency();
  }
  auto* samples = page->findChild<QLabel*>(QStringLiteral("S7-06-samples"));
  ASSERT_NE(samples, nullptr);
  EXPECT_NE(samples->text(), QStringLiteral("측정 프레임 0"));
  save(root.get(), "diagnostics-latency.png");
  now_ = start;
  lat_open_ = false;
  page->setView(DiagnosticsPage::View::Connection);
  page->setChannel(DiagnosticsPage::Channel::Live);
  save(root.get(), "diagnostics-closed.png");
}

TEST_F(HealthFidelity, Health) {
  // 61초 뒤가 캔버스 "갱신 14:32:05" 가 되도록 — 별관 두 대는 처음부터 어긋나 1분을 넘기고, 정문은 21초에 넘어 40초째
  now_ = at(14, 31, 4);
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.now = [this] { return now_; };
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  auto* page = new HealthPage(d);
  std::unique_ptr<QWidget> root(frame(page, QStringLiteral("관제센터 A · 창 › 시스템 상태")));
  page->reload();
  auto* cards = page->findChild<ui::kit::ScreenState*>(QStringLiteral("S18-02-state"));
  auto* integrity = page->findChild<ui::kit::ScreenState*>(QStringLiteral("S18-01-state"));
  ASSERT_TRUE(waitFor([&] { return cards->state() == SState::Ready && integrity->state() == SState::Ready; }));
  // 카메라별 진단(시계 차이 · 연결)까지 — 시각 오차 구역에 별관 두 대가 지켜보는 중으로 채워질 때
  ASSERT_TRUE(waitFor([&] { return page->findChild<QWidget*>(QStringLiteral("S18-04-row-1")) != nullptr; }));
  // 정문 PTZ-01 은 21초 뒤에 2초를 넘는다
  now_ += 21'000'000;
  ptz_late_ = true;
  page->reloadIntegrity();
  ASSERT_TRUE(waitFor([&] { return page->findChild<QWidget*>(QStringLiteral("S18-04-row-2")) != nullptr; }));
  // 다시 40초 뒤 — 별관 두 대는 1분을 넘겨 경고(시각 맞춤 권고), 정문은 지켜보는 중 40초(캔버스)
  now_ += 40'000'000;
  page->reloadIntegrity();
  ASSERT_TRUE(waitFor([&] { return !page->findChild<QWidget*>(QStringLiteral("S18-ntp"))->isHidden(); }));
  ASSERT_TRUE(waitFor([&] {
    auto* s = page->findChild<StatusText*>(QStringLiteral("S18-04-row-2-state"));
    return s && s->text() == QStringLiteral("지켜보는 중 40초");
  }));
  page->reloadHealth();  // 갱신 시각 = 지금(14:32:05)
  ASSERT_TRUE(waitFor([&] { return page->findChild<QLabel*>(QStringLiteral("S18-updated"))->text() == QStringLiteral("갱신 14:32:05"); }));
  EXPECT_TRUE(waitFor([&] { return timeRowsLaidOut(page); }));
  save(root.get(), "health.png");
  // openNtp — 확인 줄
  page->findChild<QAbstractButton*>(QStringLiteral("S18-04-ntp"))->click();
  EXPECT_TRUE(page->ntpOpen());
  EXPECT_TRUE(waitFor([&] { return timeRowsLaidOut(page); }));
  save(root.get(), "health-ntp.png");
  page->setNtpOpen(false);

  // v.pick — 예시 상태(캔버스 -State "암호 ERROR" · {"view":"crypto","reinit":"fail"} · "서버 끊김" 과 나란히)
  page->findChild<QAbstractButton*>(QStringLiteral("S18-view-crypto"))->click();
  EXPECT_FALSE(page->findChild<QWidget*>(QStringLiteral("S18-07"))->isHidden());
  EXPECT_TRUE(waitFor([&] { return timeRowsLaidOut(page); }));
  save(root.get(), "health-preview-crypto.png");
  page->findChild<QAbstractButton*>(QStringLiteral("S18-07-reinit"))->click();  // runReinit(예시) — idle → fail
  EXPECT_EQ(page->reinitState(), QStringLiteral("fail"));
  save(root.get(), "health-preview-crypto-fail.png");
  page->findChild<QAbstractButton*>(QStringLiteral("S18-view-stale"))->click();
  EXPECT_FALSE(page->findChild<QWidget*>(QStringLiteral("S18-offline"))->isHidden());
  page->reloadIntegrity();  // 흐린 채로 표를 다시 채운다(겹침이 났던 길)
  EXPECT_TRUE(waitFor([&] { return timeRowsLaidOut(page); }));
  save(root.get(), "health-preview-stale.png");
  page->findChild<QAbstractButton*>(QStringLiteral("S18-view-now"))->click();

  crypto_error_ = true;
  page->reloadHealth();
  ASSERT_TRUE(waitFor([&] { return !page->findChild<QWidget*>(QStringLiteral("S18-07"))->isHidden(); }));
  save(root.get(), "health-crypto.png");

  crypto_error_ = false;
  page->reloadHealth();
  ASSERT_TRUE(waitFor([&] { return page->findChild<QWidget*>(QStringLiteral("S18-07"))->isHidden(); }));
  http_.close();
  now_ += 18'000'000;
  page->reloadHealth();
  ASSERT_TRUE(waitFor([&] { return page->offline(); }));
  save(root.get(), "health-stale.png");
}
