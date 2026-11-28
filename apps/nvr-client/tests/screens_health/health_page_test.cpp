// 스트림 진단(S7) · 시스템 상태(S18) 화면 시험 — 가짜 REST 로 요소 ID · 6지표 · 시도 기록 거름 · 라이브 채널 닫힘 · 권한 없음 ·
// 지연(열린 타일 있음 / 없음) · 상태 카드 · 녹화 무결성 칸 클릭 → 재생 의도 · 서버 응답 없음 띠 · 설치(의도 · 작업 공간 · 별도 창)를 본다.
#include <QAbstractButton>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QLineEdit>
#include <QPushButton>
#include <QLabel>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/health/diagnostics_page.h"
#include "screens/health/health_page.h"
#include "screens/health/health_widgets.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/badge.h"
#include "ui/kit/data_table.h"
#include "ui/kit/format_time.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"
#include "video/live_pipeline.h"

using namespace nvr::client;
using namespace nvr::client::screens::health;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));

json stage(const char* name, qint64 t, bool ok = true, bool skipped = false, const char* detail = "") {
  return {{"stage", name}, {"t_ms", t}, {"ok", ok}, {"skipped", skipped}, {"detail", detail}};
}

json diagnostics(const char* live_state = "idle", bool gop = false) {
  const json ok = {{"attempt", 1},
                   {"started_us", 1'761'200'000'000'000LL},
                   {"ok", true},
                   {"stages", json::array({stage("RESOLVE", 1), stage("TCP_CONNECT", 4), stage("OPTIONS", 16),
                                           stage("FIRST_KEYFRAME", 700), stage("STREAMING", 700),
                                           stage("FAILED", 9000, false, false, "RTP 5초 무수신")})}};
  const json failed = {{"attempt", 2},
                       {"started_us", 1'761'200'010'000'000LL},
                       {"ok", false},
                       {"stages", json::array({stage("TCP_CONNECT", 2000, false), stage("FAILED", 2000, false, false, "연결 거부")})}};
  const json fast = {{"attempt", 3},
                     {"started_us", 1'761'200'020'000'000LL},
                     {"ok", true},
                     {"stages", json::array({stage("TCP_CONNECT", 3), stage("OPTIONS", 3, true, true), stage("FIRST_KEYFRAME", 400),
                                             stage("STREAMING", 400)})}};
  return {{"camera_id", "a"},
          {"channels",
           {{"record",
             {{"state", "streaming"},
              {"attempts", json::array({ok, failed, fast})},
              {"stats", gop ? json{{"bitrate_kbps", 4100.0}, {"fps", 20.0}, {"lost", 0}, {"jitter_ms", 0.4}, {"clock_skew_ms", 2400},
                                {"gop_ms", 2000}, {"gov_length", 40}, {"codec", "H.265"}}
                         : json{{"bitrate_kbps", 4100.0}, {"fps", 20.0}, {"lost", 0}, {"jitter_ms", 0.4}, {"clock_skew_ms", 2400}}}}},
            {"live", {{"state", live_state}, {"attempts", json::array()}, {"stats", {{"bitrate_kbps", 0}, {"fps", 0}}}}}}}};
}

class HealthScreensTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "a"}, {"name", "정문"}}, {{"id", "b"}, {"name", "로비"}},
                                              {{"id", "c"}, {"name", "후문"}}}));
    });
    http_.route("GET", "/api/v1/cameras/a/diagnostics", [this](const auto&) {
      if (forbid_) return Response::error(403, QStringLiteral("forbidden"), QStringLiteral("권한 없음"));
      json d = diagnostics("idle", gop_);
      if (gop_) d["channels"]["record"]["stats"]["gov_length"] = gov_;
      return Response::json(200, d);
    });
    http_.route("GET", "/api/v1/cameras/b/diagnostics",
                [](const auto&) { return Response::json(200, diagnostics("streaming")); });
    rest_.setBaseUrl(http_.url());
  }

  std::unique_ptr<DiagnosticsPage> diagPage(std::vector<LiveTap>* taps = nullptr) {
    DiagnosticsPage::Deps d;
    d.rest = &rest_;
    d.zone = kSeoul;
    d.now = [this] { return now_; };
    d.can = [this](const QString& perm) { return !denied_.contains(perm); };
    d.save_path = [this](const QString& suggested) {
      suggested_ = suggested;
      return save_to_;
    };
    d.lives = [taps](const QString&) { return taps ? *taps : std::vector<LiveTap>{}; };
    // 시험이 latency_ 를 넣으면 그 값, 아니면 파이프라인 통계
    d.latency = [this](const LiveTap& t) {
      if (latency_) return latency_(t);
      return t.pipeline ? t.pipeline->latency() : video::LatencyStats{};
    };
    auto page = std::make_unique<DiagnosticsPage>(d);
    page->resize(1440, 860);
    page->refreshCameras();
    return page;
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    return root->findChild<T*>(name);
  }

  static QString value(QWidget* root, const QString& card) {
    return find<StatCard>(root, card)->value();
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  bool forbid_ = false, gop_ = false;
  int gov_ = 40;
  QStringList denied_;
  qint64 now_ = 1'761'200'030'000'000LL;
  QString save_to_, suggested_;
  std::function<video::LatencyStats(const LiveTap&)> latency_;
};

}  // namespace

TEST_F(HealthScreensTest, DiagnosticsShowsStatsAndAttempts) {
  auto page = diagPage();
  auto* state = find<ui::kit::ScreenState>(page.get(), QStringLiteral("S7-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::Ready; }));
  EXPECT_EQ(page->objectName(), QStringLiteral("S7"));
  EXPECT_EQ(page->camera(), QStringLiteral("a"));
  EXPECT_EQ(find<QComboBox>(page.get(), QStringLiteral("S7-01-camera"))->count(), 3);
  EXPECT_EQ(value(page.get(), QStringLiteral("S7-02-state")), QStringLiteral("STREAMING"));
  EXPECT_EQ(find<StatCard>(page.get(), QStringLiteral("S7-02-state"))->tone(), Tone::Ok);
  EXPECT_EQ(find<StatCard>(page.get(), QStringLiteral("S7-02-state"))->mark(), Mark::Ok);  // 기호는 아이콘(글리프 아님)
  EXPECT_EQ(value(page.get(), QStringLiteral("S7-02-bitrate")), QStringLiteral("4.1 Mbps"));
  EXPECT_EQ(value(page.get(), QStringLiteral("S7-02-skew")), QStringLiteral("+2.4초"));
  EXPECT_EQ(find<StatCard>(page.get(), QStringLiteral("S7-02-skew"))->mark(), Mark::Warn);
  EXPECT_EQ(find<StatCard>(page.get(), QStringLiteral("S7-02-skew"))->tone(), Tone::Warn);
  EXPECT_EQ(find<StatCard>(page.get(), QStringLiteral("S7-02-queue"))->tone(), Tone::Muted);
  // GOP 측정이 없으면 권고는 서버 준비 중 — [카메라에 적용] 꺼짐, 확인 줄은 열리지 않는다
  EXPECT_EQ(find<QWidget>(page.get(), QStringLiteral("S7-04"))->property("advice").toString(), QStringLiteral("pending"));
  EXPECT_FALSE(find<QAbstractButton>(page.get(), QStringLiteral("S7-04-apply"))->isEnabled());
  page->setApplyOpen(true);
  EXPECT_FALSE(page->applyOpen());
  // 일반 경로 = 첫 I-frame 까지 간 마지막 시도 #1(최초 연결 700 ms) — #2 는 TCP 에서 실패
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-03-full-total"))->text(), QStringLiteral("700 ms"));
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-03-full-title"))->text(), QStringLiteral("#1 최초 연결"));
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-03-fast-total"))->text(), QStringLiteral("400 ms"));

  // 시도 기록 — 새 시도가 위
  auto* table = find<ui::kit::DataTable>(page.get(), QStringLiteral("S7-05"));
  auto* model = qobject_cast<QStandardItemModel*>(table->model());
  ASSERT_EQ(model->rowCount(), 3);
  EXPECT_EQ(model->item(0, 0)->text(), QStringLiteral("3"));
  EXPECT_EQ(model->item(1, 3)->text(), QStringLiteral("실패"));
  EXPECT_EQ(model->item(1, 3)->data(Qt::UserRole + 1).toString(), QStringLiteral("x-circle-fill"));
  EXPECT_FALSE(model->item(1, 3)->icon().isNull());
  EXPECT_EQ(model->item(2, 3)->text(), QStringLiteral("끊김"));
  // 끊김 줄은 연결 시도가 아니라 끊긴 사건 — 시각은 끊긴 때(시작 + FAILED 9000 ms), 경로 · 첫 I-frame 은 "—"
  EXPECT_EQ(model->item(2, 1)->text(),
            ui::kit::formatTime(1'761'200'000'000'000LL + 9'000'000LL, ui::kit::TimeFormat::TimeMillis, kSeoul));
  EXPECT_EQ(model->item(1, 1)->text(), ui::kit::formatTime(1'761'200'010'000'000LL, ui::kit::TimeFormat::TimeMillis, kSeoul));
  EXPECT_EQ(model->item(2, 2)->text(), QStringLiteral("—"));
  EXPECT_EQ(model->item(2, 6)->text(), QStringLiteral("—"));
  // #2 는 OPTIONS 에 닿기 전에 실패 — 앞(#1)이 STREAMING 까지 갔으니(캐시 있음) 빠른 재연결
  EXPECT_EQ(model->item(1, 2)->text(), QStringLiteral("빠른 재연결"));
  // 머리는 보관 범위(최근 50회), 받은 수는 툴팁
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-05-count"))->text(), QStringLiteral("최근 50회"));
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-05-count"))->toolTip(), QStringLiteral("받은 시도 3회"));
  // 비트레이트 상한 — 서버 stats 에 없고 카메라 프로파일도 없으면 서버 준비 중
  EXPECT_EQ(find<StatCard>(page.get(), QStringLiteral("S7-02-bitrate"))->detail(), QStringLiteral("상한 · 방식은 서버 준비 중"));
  // #1 이 9초에 끊기고 #3 이 20.4초에 첫 I-frame → 녹화 공백 11.4초
  EXPECT_FALSE(find<QWidget>(page.get(), QStringLiteral("S7-05-drop"))->isHidden());
  EXPECT_EQ(find<StatusText>(page.get(), QStringLiteral("S7-05-drop"))->text(), QStringLiteral("#1 끊김 → 녹화 공백 11.4초"));
  // fBad · fAll
  find<QAbstractButton>(page.get(), QStringLiteral("S7-05-bad"))->click();
  EXPECT_TRUE(page->badOnly());
  EXPECT_EQ(model->rowCount(), 2);
  find<QAbstractButton>(page.get(), QStringLiteral("S7-05-all"))->click();
  EXPECT_FALSE(page->badOnly());
  EXPECT_EQ(model->rowCount(), 3);

  // 끊김 → 녹화 무결성 보기 = system.health
  QSignalSpy spy(page.get(), &DiagnosticsPage::intentRequested);
  find<QAbstractButton>(page.get(), QStringLiteral("S7-05-integrity"))->click();
  ASSERT_EQ(spy.count(), 1);
  EXPECT_EQ(spy[0][0].toString(), QStringLiteral("system.health"));

  // 라이브 채널이 닫혀 있으면 안내
  find<QAbstractButton>(page.get(), QStringLiteral("S7-01-live"))->click();
  EXPECT_EQ(page->channel(), DiagnosticsPage::Channel::Live);
  auto* stack = find<QWidget>(page.get(), QStringLiteral("S7-01-closed"))->parentWidget();
  EXPECT_EQ(qobject_cast<QStackedWidget*>(stack)->currentWidget()->objectName(), QStringLiteral("S7-01-closed"));
  EXPECT_FALSE(find<QWidget>(page.get(), QStringLiteral("S7-01-test"))->isEnabled());
  EXPECT_TRUE(find<QLabel>(page.get(), QStringLiteral("S7-01-closed-detail"))->text().startsWith(QStringLiteral("시청자 0명 · 마지막 연결")));
  // chRec — 연결 보기로 돌아온다
  find<QAbstractButton>(page.get(), QStringLiteral("S7-01-record"))->click();
  EXPECT_EQ(qobject_cast<QStackedWidget*>(stack)->currentWidget()->objectName(), QStringLiteral("S7-conn"));
  // tabLat · tabConn
  find<QAbstractButton>(page.get(), QStringLiteral("S7-tab-lat"))->click();
  EXPECT_EQ(qobject_cast<QStackedWidget*>(stack)->currentWidget()->objectName(), QStringLiteral("S7-lat"));
  find<QAbstractButton>(page.get(), QStringLiteral("S7-tab-conn"))->click();
  EXPECT_EQ(qobject_cast<QStackedWidget*>(stack)->currentWidget()->objectName(), QStringLiteral("S7-conn"));
  find<QAbstractButton>(page.get(), QStringLiteral("S7-01-live"))->click();

  // 다른 카메라(camera.diagnose 가 부르는 길)
  page->setCamera(QStringLiteral("b"));
  ASSERT_TRUE(waitFor([&] { return value(page.get(), QStringLiteral("S7-02-state")) == QStringLiteral("STREAMING") &&
                                   page->camera() == QStringLiteral("b"); }));
  EXPECT_EQ(qobject_cast<QStackedWidget*>(stack)->currentWidget()->objectName(), QStringLiteral("S7-conn"));
}

// S7-04 openApply · closeApply — GOP 측정이 있으면 권고 + [카메라에 적용] → 확인 줄(스트림 재시작 · 녹화 공백 약 1초) → 취소.
// 확인 줄의 [적용](closeApply)은 켜져 있고 누르면 줄을 닫는다 — 카메라 인코더 쓰기는 2단계 REST 라 보내지 않고 "보내지 않음"을 남긴다.
// 권한이 없으면 [카메라에 적용]이 꺼지고 툴팁.
TEST_F(HealthScreensTest, DiagnosticsAdviceConfirmStep) {
  gop_ = true;
  auto page = diagPage();
  auto* state = find<ui::kit::ScreenState>(page.get(), QStringLiteral("S7-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::Ready; }));
  auto* advice = find<QWidget>(page.get(), QStringLiteral("S7-04"));
  EXPECT_EQ(advice->property("advice").toString(), QStringLiteral("advise"));
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-04-text"))->text(), QStringLiteral("GOP 2.0초 → <b>1.0초</b>"));
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-04-gov"))->text(), QStringLiteral("GovLength 40 → 20"));
  EXPECT_EQ(value(page.get(), QStringLiteral("S7-02-fps")), QStringLiteral("20.0 · 2.0초"));
  auto* apply = find<QAbstractButton>(page.get(), QStringLiteral("S7-04-apply"));
  auto* confirm = find<QWidget>(page.get(), QStringLiteral("S7-04-confirm"));
  ASSERT_TRUE(apply->isEnabled());
  EXPECT_TRUE(confirm->isHidden());
  apply->click();  // openApply
  EXPECT_TRUE(page->applyOpen());
  EXPECT_FALSE(confirm->isHidden());
  EXPECT_TRUE(apply->isHidden());
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-04-impact"))->text(), QStringLiteral("스트림 재시작 · 녹화 공백 약 1초"));
  auto* run = find<QAbstractButton>(page.get(), QStringLiteral("S7-04-run"));
  EXPECT_TRUE(run->isEnabled());
  EXPECT_TRUE(run->toolTip().contains(QStringLiteral("2단계 REST")));
  // 5초 갱신이 와도 확인 줄은 그대로(다음 응답은 GovLength 50)
  gov_ = 50;
  page->reload();
  ASSERT_TRUE(waitFor([&] { return find<QLabel>(page.get(), QStringLiteral("S7-04-gov"))->text() == QStringLiteral("GovLength 50 → 25"); }));
  EXPECT_TRUE(page->applyOpen());
  find<QAbstractButton>(page.get(), QStringLiteral("S7-04-cancel"))->click();  // closeApply(취소)
  EXPECT_FALSE(page->applyOpen());
  EXPECT_TRUE(confirm->isHidden());
  EXPECT_FALSE(apply->isHidden());
  auto* note = find<StatusText>(page.get(), QStringLiteral("S7-04-note"));
  EXPECT_TRUE(note->isHidden());  // 취소는 결과를 남기지 않는다

  // closeApply(적용) — 줄을 닫고, 보낼 곳(2단계 REST)이 없어 보내지 않았다고 남긴다. 카메라에 쓰는 요청은 없다.
  const int before = static_cast<int>(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).size());
  apply->click();
  ASSERT_TRUE(page->applyOpen());
  EXPECT_TRUE(note->isHidden());
  run->click();
  EXPECT_FALSE(page->applyOpen());
  EXPECT_TRUE(confirm->isHidden());
  EXPECT_FALSE(apply->isHidden());
  EXPECT_FALSE(note->isHidden());
  EXPECT_TRUE(note->text().startsWith(QStringLiteral("보내지 않음")));
  EXPECT_EQ(advice->property("applied").toString(), QStringLiteral("pending"));
  EXPECT_EQ(static_cast<int>(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).size()), before);
  // 다시 열면 결과 글은 숨는다
  apply->click();
  EXPECT_TRUE(note->isHidden());
  find<QAbstractButton>(page.get(), QStringLiteral("S7-04-cancel"))->click();

  // 권한 없음 — 비활성 + 툴팁
  denied_ << QStringLiteral("camera.manage");
  page->reload();
  ASSERT_TRUE(waitFor([&] { return !apply->isEnabled(); }));
  EXPECT_EQ(apply->toolTip(), QStringLiteral("권한: camera.manage 필요"));
  apply->click();
  EXPECT_FALSE(page->applyOpen());
}

// S7-02 비트레이트 설명 — 서버 stats 의 상한 · 방식이 먼저, 없으면 녹화 채널은 카메라 메인 프로파일 설정이 상한
TEST_F(HealthScreensTest, DiagnosticsBitrateLimit) {
  http_.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::json(200, json::array({{{"id", "a"}, {"name", "정문"}, {"media_profiles", json::array({{{"bitrate_kbps", 4096}}})}},
                                            {{"id", "b"}, {"name", "로비"}}}));
  });
  auto page = diagPage();
  ASSERT_TRUE(waitFor([&] {
    return find<StatCard>(page.get(), QStringLiteral("S7-02-bitrate"))->detail() == QStringLiteral("상한 4.096");
  }));
  // 서버가 상한 · 방식을 주면 그것을 쓴다
  http_.route("GET", "/api/v1/cameras/a/diagnostics", [](const auto&) {
    json d = diagnostics("idle");
    d["channels"]["record"]["stats"]["bitrate_limit_kbps"] = 2000;
    d["channels"]["record"]["stats"]["rate_control"] = "VBR";
    return Response::json(200, d);
  });
  page->reload();
  ASSERT_TRUE(waitFor([&] {
    return find<StatCard>(page.get(), QStringLiteral("S7-02-bitrate"))->detail() == QStringLiteral("상한 2 · VBR");
  }));
  // 라이브 · 서브 채널은 카메라 메인 프로파일 상한을 쓰지 않는다
  find<QAbstractButton>(page.get(), QStringLiteral("S7-01-live"))->click();
  EXPECT_NE(find<StatCard>(page.get(), QStringLiteral("S7-02-bitrate"))->detail(), QStringLiteral("상한 4.096"));
}

// 카메라 줄 · 녹화 상한은 서버 카메라 DTO 모양 그대로 — 제조사는 vendor(libs/nvrcore/src/dto.cpp:95),
// 녹화 프로파일은 record_profile 토큰(dto.cpp:116 · onvif/probe.cpp:262 — selectProfiles 는 첫 프로파일이 아닌 것을 고를 수 있다,
// apps/nvr-server/tests/onvif/probe_test.cpp:236).
TEST_F(HealthScreensTest, DiagnosticsCameraVendorAndRecordProfile) {
  http_.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::json(200, json::array({{{"id", "a"},
                                             {"name", "정문"},
                                             {"vendor", "Hanwha"},
                                             {"model", "XNP-9300RW"},
                                             {"media_profiles", json::array({{{"token", "sub"}, {"bitrate_kbps", 1024}},
                                                                             {{"token", "main"}, {"bitrate_kbps", 6144}}})},
                                             {"record_profile", "main"},
                                             {"live_profile", "sub"}}}));
  });
  auto page = diagPage();
  auto* box = find<QComboBox>(page.get(), QStringLiteral("S7-01-camera"));
  ASSERT_TRUE(waitFor([&] { return box->count() == 1; }));
  EXPECT_EQ(box->itemText(0), QStringLiteral("정문 · Hanwha XNP-9300RW"));
  ASSERT_TRUE(waitFor([&] {
    return find<StatCard>(page.get(), QStringLiteral("S7-02-bitrate"))->detail() == QStringLiteral("상한 6.144");
  })) << find<StatCard>(page.get(), QStringLiteral("S7-02-bitrate"))->detail().toStdString();
}

// 로그 내보내기 — 받은 진단 JSON 을 파일로
TEST_F(HealthScreensTest, DiagnosticsExportsLog) {
  save_to_ = test::tempDataDir() + QStringLiteral("/diag.json");
  auto page = diagPage();
  auto* exp = find<QAbstractButton>(page.get(), QStringLiteral("S7-export"));
  EXPECT_FALSE(exp->isEnabled());
  auto* state = find<ui::kit::ScreenState>(page.get(), QStringLiteral("S7-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::Ready; }));
  ASSERT_TRUE(exp->isEnabled());
  exp->click();
  EXPECT_TRUE(suggested_.startsWith(QStringLiteral("diagnostics-a-")));
  QFile f(save_to_);
  ASSERT_TRUE(f.open(QIODevice::ReadOnly));
  const json j = json::parse(f.readAll().toStdString());
  EXPECT_EQ(j["camera"], "a");
  EXPECT_EQ(j["diagnostics"]["channels"]["record"]["attempts"].size(), 3u);
  // 취소(빈 경로)면 아무것도 쓰지 않는다
  save_to_.clear();
  EXPECT_TRUE(page->exportLog().isEmpty());
}

TEST_F(HealthScreensTest, DiagnosticsNoPermission) {
  forbid_ = true;
  auto page = diagPage();
  auto* state = find<ui::kit::ScreenState>(page.get(), QStringLiteral("S7-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::NoPermission; }));
}

// 로그아웃 — 페이지는 앱 동안 하나라 앞 사용자의 카메라 · 목록 · 진단 결과가 다음 사용자에게 보이면 안 된다
TEST_F(HealthScreensTest, DiagnosticsSignedOutClearsPreviousUser) {
  auto page = diagPage();
  page->setCamera(QStringLiteral("b"));
  ASSERT_TRUE(waitFor([&] { return page->camera() == QStringLiteral("b") &&
                                   value(page.get(), QStringLiteral("S7-02-state")) == QStringLiteral("STREAMING"); }));
  auto* table = find<ui::kit::DataTable>(page.get(), QStringLiteral("S7-05"));
  ASSERT_GT(table->model()->rowCount(), 0);

  page->signedOut();
  EXPECT_EQ(find<QComboBox>(page.get(), QStringLiteral("S7-01-camera"))->count(), 0);
  EXPECT_TRUE(page->camera().isEmpty());
  for (const char* id : {"state", "bitrate", "fps", "loss", "skew", "queue"}) {
    auto* card = find<StatCard>(page.get(), QStringLiteral("S7-02-%1").arg(QLatin1String(id)));
    EXPECT_TRUE(card->value().isEmpty()) << id;
    EXPECT_TRUE(card->detail().isEmpty()) << id;
  }
  EXPECT_EQ(table->model()->rowCount(), 0);
  EXPECT_TRUE(find<QLabel>(page.get(), QStringLiteral("S7-03-full-total"))->text().isEmpty());
  EXPECT_FALSE(find<QWidget>(page.get(), QStringLiteral("S7-export"))->isEnabled());
  EXPECT_FALSE(page->applyOpen());
  for (QLabel* l : page->findChildren<QLabel*>())
    for (const QString& name : {QStringLiteral("로비"), QStringLiteral("정문"), QStringLiteral("후문")})
      EXPECT_FALSE(l->text().contains(name)) << l->objectName().toStdString();
  // 늦게 온 응답이 지운 것을 되살리지 않는다
  QTest::qWait(100);
  EXPECT_TRUE(value(page.get(), QStringLiteral("S7-02-state")).isEmpty());
}

TEST_F(HealthScreensTest, DiagnosticsLatencyReadsOpenTile) {
  std::vector<LiveTap> taps;
  auto page = diagPage(&taps);
  ASSERT_TRUE(waitFor([&] { return page->camera() == QStringLiteral("a"); }));
  find<QAbstractButton>(page.get(), QStringLiteral("S7-tab-lat"))->click();
  EXPECT_EQ(page->view(), DiagnosticsPage::View::Latency);
  auto* lat = find<ui::kit::ScreenState>(page.get(), QStringLiteral("S7-06-state"));
  EXPECT_EQ(lat->state(), SState::Empty);
  EXPECT_EQ(find<QLabel>(page.get(), QStringLiteral("S7-06-samples"))->text(), QStringLiteral("측정 프레임 0"));

  // 타일이 열렸지만 아직 표시한 프레임이 없다 — 표본을 모으는 중
  video::LivePipeline pipeline;
  taps.push_back({QStringLiteral("a"), &pipeline});
  page->refreshLatency();
  EXPECT_EQ(lat->state(), SState::Ready);
  EXPECT_EQ(find<StatCard>(page.get(), QStringLiteral("S7-06-pc"))->tone(), Tone::Muted);
  auto* model = qobject_cast<QStandardItemModel*>(find<ui::kit::DataTable>(page.get(), QStringLiteral("S7-06"))->model());
  EXPECT_EQ(model->rowCount(), 0);
  EXPECT_EQ(model->columnCount(), 6);  // 구간 · p50 · p95 · p99 · 목표 · 판정

  // 표본 — 70초 동안 1초마다 하나. 앞 9초는 PC 합계 p99 90 ms, 뒤 61초는 30 ms(창마다 값이 달라야 한다)
  int tick = 0;
  latency_ = [&tick](const LiveTap&) {
    video::LatencyStats s;
    s.samples = 30;
    s.displayed = static_cast<uint64_t>(30 * (tick + 1));
    s.client_p50_ms = 14;
    s.client_p99_ms = tick < 9 ? 90 : 30;
    s.queue_p50_ms = 3;
    s.queue_p99_ms = 8;
    s.decode_p50_ms = 4;
    s.decode_p99_ms = 6;
    s.present_p50_ms = 7;
    s.present_p99_ms = 12;
    return s;
  };
  for (tick = 0; tick < 70; ++tick) {
    now_ += 1'000'000;
    page->refreshLatency();
  }
  auto* samples = find<QLabel>(page.get(), QStringLiteral("S7-06-samples"));
  // w.pick — 10분(처음) · 1분 · 1시간. 고른 창의 값으로 다시 그린다
  EXPECT_EQ(page->latencyWindow(), DiagnosticsPage::Window::Min10);
  EXPECT_TRUE(find<QAbstractButton>(page.get(), QStringLiteral("S7-06-win-10m"))->isChecked());
  EXPECT_EQ(value(page.get(), QStringLiteral("S7-06-pc")), QStringLiteral("90 ms"));  // 70초가 모두 10분 안
  ASSERT_EQ(model->rowCount(), 7);
  EXPECT_EQ(model->item(5, 3)->text(), QStringLiteral("90"));  // PC 합계 p99
  const QString ten = samples->text();
  EXPECT_NE(ten, QStringLiteral("측정 프레임 0"));
  find<QAbstractButton>(page.get(), QStringLiteral("S7-06-win-1m"))->click();
  EXPECT_EQ(page->latencyWindow(), DiagnosticsPage::Window::Min1);
  EXPECT_TRUE(find<QAbstractButton>(page.get(), QStringLiteral("S7-06-win-1m"))->isChecked());
  EXPECT_EQ(value(page.get(), QStringLiteral("S7-06-pc")), QStringLiteral("30 ms"));  // 마지막 1분은 30 ms 만
  EXPECT_EQ(model->item(5, 3)->text(), QStringLiteral("30"));
  EXPECT_NE(samples->text(), ten);  // 창 안의 표시 프레임 수도 줄어든다
  find<QAbstractButton>(page.get(), QStringLiteral("S7-06-win-1h"))->click();
  EXPECT_EQ(page->latencyWindow(), DiagnosticsPage::Window::Hour1);
  EXPECT_EQ(value(page.get(), QStringLiteral("S7-06-pc")), QStringLiteral("90 ms"));
  EXPECT_EQ(samples->text(), ten);
  // 측정 초기화 — 모은 표본(0 이 아님)을 버린다
  auto* reset = find<QAbstractButton>(page.get(), QStringLiteral("S7-06-reset"));
  EXPECT_TRUE(reset->isEnabled());
  reset->click();
  EXPECT_EQ(samples->text(), QStringLiteral("측정 프레임 0"));
  EXPECT_EQ(model->rowCount(), 0);
  EXPECT_EQ(value(page.get(), QStringLiteral("S7-06-pc")), QStringLiteral("—"));
  EXPECT_EQ(find<ui::kit::ScreenState>(page.get(), QStringLiteral("S7-06-hist-state"))->state(), SState::Empty);
  // 초기화 뒤 다음 표본부터 다시 모은다
  now_ += 1'000'000;
  page->refreshLatency();
  EXPECT_NE(samples->text(), QStringLiteral("측정 프레임 0"));
  latency_ = nullptr;
}

TEST_F(HealthScreensTest, HealthCardsIntegrityAndOffline) {
  constexpr qint64 kH = 3'600'000'000LL;
  const qint64 now = QDateTime(QDate(2026, 10, 23), QTime(15, 30), kSeoul).toMSecsSinceEpoch() * 1000;
  const qint64 from = QDateTime(QDate(2026, 10, 22), QTime(16, 0), kSeoul).toMSecsSinceEpoch() * 1000;
  http_.route("GET", "/api/v1/system/health", [](const auto&) {
    return Response::json(200, {{"kcrypto_state", "APPROVED"}, {"cameras", 3}, {"recording", 2}, {"role", "active"}, {"epoch", 4}});
  });
  http_.route("GET", "/api/v1/recordings/timeline", [=](const auto&) {
    return Response::json(
        200, {{"cameras", json::array({{{"id", "a"}, {"spans", json::array({json::array({from, now, 1})})}},
                                       {{"id", "b"},
                                        {"spans", json::array({json::array({from, from + 5 * kH, 1}),
                                                               json::array({from + 6 * kH, now, 1})})}},
                                       {{"id", "c"}, {"spans", json::array()}}})}});
  });
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.now = [now] { return now; };
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  HealthPage page(d);
  page.resize(1440, 900);
  EXPECT_EQ(page.objectName(), QStringLiteral("S18"));
  page.reload();
  auto* cards = find<ui::kit::ScreenState>(&page, QStringLiteral("S18-02-state"));
  auto* integrity = find<ui::kit::ScreenState>(&page, QStringLiteral("S18-01-state"));
  ASSERT_TRUE(waitFor([&] { return cards->state() == SState::Ready && integrity->state() == SState::Ready; }));
  // 닫힌 세그먼트 기준: a · b 는 녹화가 이어지고(b 는 지난 공백 1) c 는 기록 없음
  ASSERT_TRUE(waitFor([&] { return find<StatCard>(&page, QStringLiteral("S18-02-recording"))->detail().contains(QStringLiteral("공백 1")); }));
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-recording")), QStringLiteral("2 / 3"));
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-recording"))->tone(), Tone::Warn);
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-recording"))->detail(), QStringLiteral("공백 1 · 기록 없음 1"));
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-crypto")), QStringLiteral("APPROVED"));
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-crypto"))->mark(), Mark::Ok);
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-cluster")), QStringLiteral("Active"));
  // 카메라 연결 — 카메라별 진단(a · b 는 streaming, c 는 진단 없음)
  ASSERT_TRUE(waitFor([&] { return value(&page, QStringLiteral("S18-02-connection")) == QStringLiteral("2 / 2"); }));
  EXPECT_TRUE(find<StatCard>(&page, QStringLiteral("S18-02-connection"))->detail().contains(QStringLiteral("재연결 평균 0.40초")));
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-storage"))->tone(), Tone::Muted);  // 볼륨 값이 응답에 없다
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-license"))->tone(), Tone::Muted);
  EXPECT_EQ(find<ui::kit::ScreenState>(&page, QStringLiteral("S18-04-state"))->state(), SState::Ready);
  // 서버 시계는 응답에 없음, 카메라 a · b 는 +2.4초 — 1분 전이라 지켜보는 중(경고 아님)
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-04-server-state"))->text(), QStringLiteral("서버 응답에 없음"));
  EXPECT_TRUE(find<StatusText>(&page, QStringLiteral("S18-04-row-0-state"))->text().startsWith(QStringLiteral("지켜보는 중")));
  EXPECT_TRUE(find<QWidget>(&page, QStringLiteral("S18-ntp"))->isHidden());
  EXPECT_FALSE(find<QAbstractButton>(&page, QStringLiteral("S18-04-ntp"))->isEnabled());
  EXPECT_EQ(find<ui::kit::ScreenState>(&page, QStringLiteral("S18-03-state"))->state(), SState::ServerPending);
  EXPECT_TRUE(find<QWidget>(&page, QStringLiteral("S18-07"))->isHidden());
  EXPECT_EQ(find<QLabel>(&page, QStringLiteral("S18-06-decoder"))->text(), QStringLiteral("열린 라이브 없음"));
  // 공백 카메라 1대(녹화 수는 무결성으로 판정)
  EXPECT_EQ(page.issueCount(), 1);
  EXPECT_EQ(find<ui::kit::Badge>(&page, QStringLiteral("S18-issues"))->text(), QStringLiteral("문제 1건"));
  const auto reqs = http_.requests("GET", QStringLiteral("/api/v1/recordings/timeline"));
  ASSERT_FALSE(reqs.isEmpty());
  EXPECT_EQ(reqs.back().query.queryItemValue(QStringLiteral("cameras")), QStringLiteral("a,b,c"));
  EXPECT_EQ(reqs.back().query.queryItemValue(QStringLiteral("from")).toLongLong(), from);

  // 문제 카메라 b 가 첫 줄 — 5번째 칸(21:00)을 누르면 그 시각 재생
  QSignalSpy spy(&page, &HealthPage::intentRequested);
  auto* grid = find<QWidget>(&page, QStringLiteral("S18-01"));
  page.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&page));
  spy.clear();
  QTest::mouseClick(grid, Qt::LeftButton, {}, QPoint(130 + int((grid->width() - 130 - 64 - 8) / 24.0 * 5.5), 20 + 11));
  ASSERT_GE(spy.count(), 1);
  EXPECT_EQ(spy.back()[0].toString(), QStringLiteral("playback.open"));
  const QVariantMap args = spy.back()[1].toMap();
  EXPECT_EQ(args.value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("b")});
  EXPECT_EQ(args.value(QStringLiteral("at_us")).toLongLong(), from + 5 * kH);
  EXPECT_TRUE(find<QAbstractButton>(&page, QStringLiteral("S18-01-diagnose"))->text().startsWith(QStringLiteral("로비")));

  // 서버 응답 없음 — 값은 그대로, 띠
  http_.close();
  page.reloadHealth();
  ASSERT_TRUE(waitFor([&] { return page.offline(); }));
  EXPECT_FALSE(find<QWidget>(&page, QStringLiteral("S18-offline"))->isHidden());
  EXPECT_TRUE(find<StatusText>(&page, QStringLiteral("S18-offline-text"))->text().startsWith(QStringLiteral("서버 응답 없음")));
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-offline-text"))->mark(), Mark::Warn);
  EXPECT_TRUE(find<QLabel>(&page, QStringLiteral("S18-offline-detail"))->text().contains(QStringLiteral("값 · 다시 연결 중")));
  // 직전 값을 흐리게 유지
  EXPECT_NE(find<QWidget>(&page, QStringLiteral("S18-body"))->graphicsEffect(), nullptr);
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-crypto")), QStringLiteral("APPROVED"));
  EXPECT_EQ(cards->state(), SState::Ready);
  page.hide();
}

// S18-07 runReinit — 암호 모듈 ERROR 띠 → [재초기화 실행] → 사유 · 비밀번호(재인증) → POST /system/crypto/reinit
// 실패면 "실패 · 원인 · 시각 · 감사 기록됨" + [다시 실행], 통과면 상태를 다시 받아 띠가 사라진다. 자동 강등 남은 초.
TEST_F(HealthScreensTest, HealthCryptoReinitFlow) {
  QString crypto = QStringLiteral("ERROR");
  http_.route("GET", "/api/v1/system/health", [&crypto](const auto&) {
    return Response::json(200, {{"kcrypto_state", crypto.toStdString()}, {"cameras", 3}, {"recording", 0}, {"role", "active"}, {"epoch", 4}});
  });
  int reinit_status = 500;
  http_.route("POST", "/api/v1/system/crypto/reinit", [&](const auto&) {
    if (reinit_status == 200) {
      crypto = QStringLiteral("APPROVED");
      return Response::json(200, {{"state", "APPROVED"}});
    }
    return Response::error(500, QStringLiteral("selftest_failed"), QStringLiteral("KAT ARIA-256-GCM 불일치"));
  });
  qint64 t = QDateTime(QDate(2026, 10, 23), QTime(14, 30, 2), kSeoul).toMSecsSinceEpoch() * 1000;
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.now = [&t] { return t; };
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  d.can = [this](const QString& perm) { return !denied_.contains(perm); };
  HealthPage page(d);
  page.resize(1440, 900);
  page.reloadHealth();
  auto* band = find<QWidget>(&page, QStringLiteral("S18-07"));
  ASSERT_TRUE(waitFor([&] { return !band->isHidden(); }));
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-crypto")), QStringLiteral("ERROR"));
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-crypto"))->tone(), Tone::Bad);
  EXPECT_EQ(find<ui::kit::Badge>(&page, QStringLiteral("S18-issues"))->kind(), ui::kit::BadgeKind::Error);
  // 자동 강등 — 처음 본 때부터 60초
  t += 14'000'000;
  page.reloadHealth();
  ASSERT_TRUE(waitFor([&] { return find<QLabel>(&page, QStringLiteral("S18-07-demote"))->text() == QStringLiteral("46초 남음"); }));
  EXPECT_TRUE(find<QLabel>(&page, QStringLiteral("S18-07-stop"))->text().contains(QStringLiteral("녹화 중지 14초 · 3대")));
  EXPECT_EQ(page.reinitState(), QStringLiteral("idle"));
  EXPECT_TRUE(find<QAbstractButton>(&page, QStringLiteral("S18-07-reinit-again"))->isHidden());

  // runReinit — [재초기화 실행]을 누르면 재인증 창이 뜬다 → 실패
  auto* reinit_button = find<QAbstractButton>(&page, QStringLiteral("S18-07-reinit"));
  ASSERT_TRUE(reinit_button->isEnabled());
  EXPECT_EQ(page.findChild<QDialog*>(QStringLiteral("S18-07-reinit-dialog")), nullptr);
  reinit_button->click();
  QDialog* dlg = page.findChild<QDialog*>(QStringLiteral("S18-07-reinit-dialog"));
  ASSERT_NE(dlg, nullptr);
  auto* ok = dlg->findChild<QPushButton*>(QStringLiteral("S18-07-reinit-dialog-ok"));
  EXPECT_FALSE(ok->isEnabled());  // 사유 · 비밀번호가 있어야
  dlg->findChild<QLineEdit*>(QStringLiteral("S18-07-reinit-dialog-reason"))->setText(QStringLiteral("모듈 ERROR 복구"));
  dlg->findChild<QLineEdit*>(QStringLiteral("S18-07-reinit-dialog-password"))->setText(QStringLiteral("pw"));
  ASSERT_TRUE(ok->isEnabled());
  ok->click();
  ASSERT_TRUE(waitFor([&] { return page.reinitState() == QStringLiteral("fail"); }));
  const auto posts = http_.requests("POST", QStringLiteral("/api/v1/system/crypto/reinit"));
  ASSERT_EQ(posts.size(), 1);
  EXPECT_EQ(posts[0].json()["reason"], "모듈 ERROR 복구");
  EXPECT_EQ(posts[0].json()["password"], "pw");
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-07-result"))->text(), QStringLiteral("실패 · KAT ARIA-256-GCM 불일치"));
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-07-result"))->mark(), Mark::Bad);
  EXPECT_TRUE(find<QLabel>(&page, QStringLiteral("S18-07-result-time"))->text().endsWith(QStringLiteral("감사 기록됨")));
  EXPECT_FALSE(find<QAbstractButton>(&page, QStringLiteral("S18-07-reinit-again"))->isHidden());
  EXPECT_TRUE(find<QAbstractButton>(&page, QStringLiteral("S18-07-reinit"))->isHidden());
  // 서버가 자가시험 결과로 실패를 돌려주었다 — S18-05 자가시험 줄에 그 시각
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-05-selftest"))->text(), QStringLiteral("14:30:16 재시험 실패"));
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-05-selftest"))->mark(), Mark::Bad);

  // [다시 실행] — 새 재인증 창(닫힌 앞 창은 지워지기 전일 수 있어 마지막에 만든 것) → 통과하면 상태를 다시 받아 띠가 사라진다
  reinit_status = 200;
  const auto before = page.findChildren<QDialog*>(QStringLiteral("S18-07-reinit-dialog")).size();
  find<QAbstractButton>(&page, QStringLiteral("S18-07-reinit-again"))->click();
  const auto dialogs = page.findChildren<QDialog*>(QStringLiteral("S18-07-reinit-dialog"));
  ASSERT_EQ(dialogs.size(), before + 1);
  dlg = dialogs.last();
  dlg->findChild<QLineEdit*>(QStringLiteral("S18-07-reinit-dialog-reason"))->setText(QStringLiteral("재시도"));
  dlg->findChild<QLineEdit*>(QStringLiteral("S18-07-reinit-dialog-password"))->setText(QStringLiteral("pw"));
  dlg->findChild<QPushButton*>(QStringLiteral("S18-07-reinit-dialog-ok"))->click();
  ASSERT_TRUE(waitFor([&] { return band->isHidden(); }));
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-crypto")), QStringLiteral("APPROVED"));
  EXPECT_EQ(page.reinitState(), QStringLiteral("idle"));
  EXPECT_EQ(page.askReinit(), nullptr);  // ERROR 가 아니면 열지 않는다

  // 권한 없음 — 비활성 + 툴팁
  crypto = QStringLiteral("ERROR");
  denied_ << QStringLiteral("system.config");
  page.reloadHealth();
  ASSERT_TRUE(waitFor([&] { return !band->isHidden(); }));
  auto* reinit = find<QAbstractButton>(&page, QStringLiteral("S18-07-reinit"));
  EXPECT_FALSE(reinit->isEnabled());
  EXPECT_EQ(reinit->toolTip(), QStringLiteral("권한: system.config 필요"));
  EXPECT_EQ(page.askReinit(), nullptr);
}

// S18-04 openNtp · closeNtp — 카메라 시계 차이가 2초 넘게 1분 이어지면 경고 띠 + [일괄 NTP 적용…] → 확인 줄(n대 · 서버 · 불연속) → 취소.
// [적용]은 사유 + 대상 수 입력(2차 확인) 뒤에 켜지고, 일괄 NTP 는 3단계 서버 기능이라 보내지 않고 알린다. 서버 시계는 health clock 으로.
TEST_F(HealthScreensTest, HealthClockSkewAndNtpConfirm) {
  http_.route("GET", "/api/v1/system/health", [](const auto&) {
    return Response::json(200, {{"kcrypto_state", "APPROVED"}, {"cameras", 3}, {"recording", 3}, {"role", "active"},
                                {"clock", {{"synced", true}, {"offset_ms", 3}, {"source", "10.0.0.10"}, {"checked_us", 1}}}});
  });
  http_.route("GET", "/api/v1/recordings/timeline", [](const auto&) { return Response::json(200, {{"cameras", json::array()}}); });
  qint64 t = QDateTime(QDate(2026, 10, 23), QTime(14, 30, 0), kSeoul).toMSecsSinceEpoch() * 1000;
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.now = [&t] { return t; };
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  d.can = [this](const QString& perm) { return !denied_.contains(perm); };
  HealthPage page(d);
  page.resize(1440, 900);
  page.reload();
  ASSERT_TRUE(waitFor([&] { return find<QWidget>(&page, QStringLiteral("S18-04-row-0")) != nullptr; }));
  EXPECT_EQ(find<QLabel>(&page, QStringLiteral("S18-04-server-offset"))->text(), QStringLiteral("+0.003초"));
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-04-server-state"))->text(), QStringLiteral("동기"));
  EXPECT_TRUE(find<QWidget>(&page, QStringLiteral("S18-ntp"))->isHidden());  // 아직 1분 전
  // 1분 넘게 이어짐 → 경고
  t += 61'000'000;
  page.reloadIntegrity();
  ASSERT_TRUE(waitFor([&] { return !find<QWidget>(&page, QStringLiteral("S18-ntp"))->isHidden(); }));
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-ntp-title"))->text(), QStringLiteral("카메라 시계 어긋남 2대"));
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-04-row-0-state"))->text(), QStringLiteral("시각 맞춤 권고"));
  EXPECT_EQ(page.issueCount(), 2);
  auto* ntp = find<QAbstractButton>(&page, QStringLiteral("S18-04-ntp"));
  auto* confirm = find<QWidget>(&page, QStringLiteral("S18-04-ntp-confirm"));
  ASSERT_TRUE(ntp->isEnabled());
  ntp->click();  // openNtp
  EXPECT_TRUE(page.ntpOpen());
  EXPECT_FALSE(confirm->isHidden());
  EXPECT_EQ(find<QLabel>(&page, QStringLiteral("S18-04-ntp-title"))->text(), QStringLiteral("2대에 NTP 10.0.0.10 설정"));
  auto* run = find<QAbstractButton>(&page, QStringLiteral("S18-04-ntp-apply"));
  EXPECT_FALSE(run->isEnabled());
  find<QAbstractButton>(&page, QStringLiteral("S18-04-ntp-cancel"))->click();  // closeNtp(취소)
  EXPECT_FALSE(page.ntpOpen());
  EXPECT_TRUE(confirm->isHidden());
  EXPECT_FALSE(ntp->isHidden());
  auto* note = find<StatusText>(&page, QStringLiteral("S18-04-ntp-note"));
  EXPECT_TRUE(note->isHidden());

  // closeNtp(적용) — 위험 동작: 영향(대상 이름) + 사유 + 대상 수 입력이 있어야 [적용]이 켜진다
  ntp->click();
  ASSERT_TRUE(page.ntpOpen());
  EXPECT_TRUE(find<QLabel>(&page, QStringLiteral("S18-04-ntp-targets"))->text().startsWith(QStringLiteral("대상: ")));
  auto* reason = find<QLineEdit>(&page, QStringLiteral("S18-04-ntp-reason"));
  auto* check = find<QLineEdit>(&page, QStringLiteral("S18-04-ntp-check"));
  EXPECT_EQ(run->toolTip(), QStringLiteral("사유를 적어야 합니다(감사 기록)"));
  reason->setText(QStringLiteral("시각 맞춤"));
  EXPECT_FALSE(run->isEnabled());
  EXPECT_EQ(run->toolTip(), QStringLiteral("대상 수 2 을 입력해야 합니다"));
  check->setText(QStringLiteral("3"));
  EXPECT_FALSE(run->isEnabled());
  check->setText(QStringLiteral("2"));
  ASSERT_TRUE(run->isEnabled());
  run->click();
  EXPECT_FALSE(page.ntpOpen());
  EXPECT_TRUE(confirm->isHidden());
  EXPECT_FALSE(note->isHidden());
  EXPECT_TRUE(note->text().startsWith(QStringLiteral("보내지 않음")));
  EXPECT_TRUE(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).isEmpty());
  // 다시 열면 사유 · 확인 · 결과는 새로
  ntp->click();
  EXPECT_TRUE(reason->text().isEmpty());
  EXPECT_TRUE(check->text().isEmpty());
  EXPECT_TRUE(note->isHidden());
  EXPECT_FALSE(run->isEnabled());

  // 권한 없음 — [일괄 NTP 적용…] 비활성 + 툴팁, 열린 줄은 닫힌다
  denied_ << QStringLiteral("camera.manage");
  page.reloadIntegrity();
  ASSERT_TRUE(waitFor([&] { return !ntp->isEnabled(); }));
  EXPECT_EQ(ntp->toolTip(), QStringLiteral("권한: camera.manage 필요"));
  EXPECT_FALSE(page.ntpOpen());
}

// S18 v.pick — 예시 상태(현재 · 암호 ERROR · 서버 끊김). 예시는 띠 · 카드 · 무결성을 그 상태로 그리고 "예시 — 실제 상태 아님"을 단다.
// 예시의 [재초기화 실행](runReinit)은 서버에 보내지 않고 캔버스처럼 idle → fail 을 보이며, v.pick 은 재초기화를 idle 로 되돌린다.
// 예시 서버 끊김의 [다시 시도]는 꺼진다. /cluster/status 로 이중화 카드 · S18-07 ② · 노드 이름을 채운다.
TEST_F(HealthScreensTest, HealthPreviewAndCluster) {
  const qint64 now = QDateTime(QDate(2026, 10, 23), QTime(15, 30), kSeoul).toMSecsSinceEpoch() * 1000;
  const qint64 from = QDateTime(QDate(2026, 10, 22), QTime(16, 0), kSeoul).toMSecsSinceEpoch() * 1000;
  http_.route("GET", "/api/v1/system/health", [](const auto&) {
    return Response::json(200, {{"kcrypto_state", "APPROVED"}, {"cameras", 3}, {"recording", 2}, {"role", "active"}, {"epoch", 4}});
  });
  http_.route("GET", "/api/v1/recordings/timeline", [=](const auto&) {
    return Response::json(200, {{"cameras", json::array({{{"id", "a"}, {"spans", json::array({json::array({from, now, 1})})}},
                                                         {{"id", "b"}, {"spans", json::array({json::array({from, now, 1})})}},
                                                         {{"id", "c"}, {"spans", json::array()}}})}});
  });
  http_.route("GET", "/api/v1/cluster/status", [=](const auto&) {
    return Response::json(200, {{"node", "NODE-A"}, {"name", "NODE-A"}, {"role", "active"},
                                {"replication", {{"lag_ms", 200}}}, {"witness_reach", {{"NODE-A", true}, {"NODE-B", true}}},
                                {"peers", json::array({{{"node", "NODE-B"}, {"role", "standby"}, {"last_ok_us", now}}})}});
  });
  qint64 t = now;
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.now = [&t] { return t; };
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  d.can = [this](const QString& perm) { return !denied_.contains(perm); };
  HealthPage page(d);
  page.resize(1440, 900);
  page.reload();
  ASSERT_TRUE(waitFor([&] { return value(&page, QStringLiteral("S18-02-cluster")) == QStringLiteral("A Active · B Standby"); }));
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-cluster"))->detail(), QStringLiteral("복제 지연 0.2초 · 증인 정상"));
  auto* integrity = find<ui::kit::ScreenState>(&page, QStringLiteral("S18-01-state"));
  ASSERT_TRUE(waitFor([&] { return integrity->state() == SState::Ready; }));
  // 진단 응답(카메라 연결 카드)까지 — 그 뒤로 문제 수가 바뀌지 않게
  ASSERT_TRUE(waitFor([&] { return value(&page, QStringLiteral("S18-02-connection")) == QStringLiteral("2 / 2"); }));
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-recording"))->value(), QStringLiteral("2 / 3"));
  EXPECT_EQ(page.issueCount(), 0);
  auto* band = find<QWidget>(&page, QStringLiteral("S18-07"));
  auto* offline = find<QWidget>(&page, QStringLiteral("S18-offline"));
  auto* note = find<QLabel>(&page, QStringLiteral("S18-preview-note"));
  EXPECT_TRUE(band->isHidden());
  EXPECT_TRUE(note->isHidden());

  // 노드 이름은 /cluster/status 의 이름(캔버스 NODE-A · NODE-B)
  EXPECT_EQ(find<QLabel>(&page, QStringLiteral("S18-05-node-name"))->text(), QStringLiteral("NODE-A"));
  EXPECT_EQ(find<QLabel>(&page, QStringLiteral("S18-05-peer-name"))->text(), QStringLiteral("NODE-B"));

  // 암호 ERROR 예시 — 띠 · 카드 · 무결성(녹화하던 a · b 가 진행 중 공백). ERROR 시작 = 고른 때 − 14초(캔버스 "46초 남음")
  // (시간은 1분 안에서만 움직인다 — 카메라 a · b 의 +2.4초 시계 차이가 1분을 넘으면 문제 수에 들어간다)
  t += 20'000'000;
  find<QAbstractButton>(&page, QStringLiteral("S18-view-crypto"))->click();
  EXPECT_EQ(find<QLabel>(&page, QStringLiteral("S18-07-stop"))->text(), QStringLiteral("NODE-A 녹화 중지 14초 · 2대"));
  EXPECT_EQ(find<QLabel>(&page, QStringLiteral("S18-07-demote"))->text(), QStringLiteral("46초 남음"));
  EXPECT_EQ(find<QLabel>(&page, QStringLiteral("S18-07-step2-title"))->text(), QStringLiteral("<b>2</b>&nbsp; NODE-B 로 전환"));
  EXPECT_TRUE(find<StatCard>(&page, QStringLiteral("S18-02-crypto"))->detail().startsWith(QStringLiteral("NODE-A · ")));
  t += 14'000'000;
  page.reloadHealth();  // 1초 갱신과 같은 경로 — 고른 때부터 센다
  ASSERT_TRUE(waitFor([&] { return find<QLabel>(&page, QStringLiteral("S18-07-demote"))->text() == QStringLiteral("32초 남음"); }));
  EXPECT_EQ(page.preview(), HealthPage::Preview::Crypto);
  EXPECT_FALSE(band->isHidden());
  EXPECT_FALSE(note->isHidden());
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-crypto")), QStringLiteral("ERROR"));
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-recording"))->tone(), Tone::Bad);
  EXPECT_TRUE(find<StatCard>(&page, QStringLiteral("S18-02-recording"))->detail().startsWith(QStringLiteral("암호 모듈 ERROR")));
  EXPECT_TRUE(find<QLabel>(&page, QStringLiteral("S18-07-stop"))->text().contains(QStringLiteral("· 2대")));
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-cluster"))->detail(), QStringLiteral("B 승격 가능 · 증인 정상"));
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-07-standby"))->text(), QStringLiteral("B Standby 정상"));
  EXPECT_EQ(find<ui::kit::Badge>(&page, QStringLiteral("S18-issues"))->kind(), ui::kit::BadgeKind::Error);
  EXPECT_EQ(page.issueCount(), 1);  // 암호 하나 — 그것이 만든 진행 중 공백 2대는 따로 세지 않는다
  // runReinit(예시) — [재초기화 실행]은 켜져 있고, 누르면 서버에 보내지 않고 캔버스처럼 idle → fail(예시 값)
  auto* reinit = find<QAbstractButton>(&page, QStringLiteral("S18-07-reinit"));
  auto* again = find<QAbstractButton>(&page, QStringLiteral("S18-07-reinit-again"));
  ASSERT_TRUE(reinit->isEnabled());
  EXPECT_TRUE(reinit->toolTip().startsWith(QStringLiteral("예시")));
  EXPECT_EQ(page.askReinit(), nullptr);  // 재인증 창은 실제 ERROR 에서만
  reinit->click();
  EXPECT_EQ(page.reinitState(), QStringLiteral("fail"));
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-07-result"))->text(), QStringLiteral("실패 · KAT ARIA-256-GCM 불일치(예시)"));
  EXPECT_TRUE(reinit->isHidden());
  EXPECT_FALSE(again->isHidden());
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-05-selftest"))->text(), QStringLiteral("15:30:34 재시험 실패"));
  EXPECT_EQ(page.findChild<QDialog*>(QStringLiteral("S18-07-reinit-dialog")), nullptr);
  again->click();  // 다시 실행도 같은 결과(예시)
  EXPECT_EQ(page.reinitState(), QStringLiteral("fail"));
  EXPECT_TRUE(http_.requests("POST", QStringLiteral("/api/v1/system/crypto/reinit")).isEmpty());
  // v.pick 은 재초기화 단계를 처음으로(캔버스 pick: reinit 'idle') — 같은 예시를 다시 골라도
  find<QAbstractButton>(&page, QStringLiteral("S18-view-crypto"))->click();
  EXPECT_EQ(page.reinitState(), QStringLiteral("idle"));
  EXPECT_FALSE(reinit->isHidden());
  EXPECT_TRUE(again->isHidden());
  reinit->click();
  ASSERT_EQ(page.reinitState(), QStringLiteral("fail"));

  // 서버 끊김 예시 — 띠 + 직전 값 흐리게, [다시 시도]는 꺼짐, 암호 띠는 사라진다
  find<QAbstractButton>(&page, QStringLiteral("S18-view-stale"))->click();
  EXPECT_EQ(page.preview(), HealthPage::Preview::Stale);
  EXPECT_EQ(page.reinitState(), QStringLiteral("idle"));
  EXPECT_TRUE(band->isHidden());
  EXPECT_FALSE(offline->isHidden());
  EXPECT_FALSE(page.offline());  // 실제로 끊긴 것은 아니다
  EXPECT_NE(find<QWidget>(&page, QStringLiteral("S18-body"))->graphicsEffect(), nullptr);
  // 예시는 고르기 18초 전 값을 마지막 값으로 본다(캔버스 "서버 응답 없음 18초")
  EXPECT_EQ(find<StatusText>(&page, QStringLiteral("S18-offline-text"))->text(), QStringLiteral("서버 응답 없음 18초"));
  EXPECT_FALSE(find<QAbstractButton>(&page, QStringLiteral("S18-offline-retry"))->isEnabled());
  EXPECT_EQ(value(&page, QStringLiteral("S18-02-crypto")), QStringLiteral("APPROVED"));

  // 현재 — 모두 서버가 준 그대로
  find<QAbstractButton>(&page, QStringLiteral("S18-view-now"))->click();
  EXPECT_EQ(page.preview(), HealthPage::Preview::Now);
  EXPECT_TRUE(band->isHidden());
  EXPECT_TRUE(offline->isHidden());
  EXPECT_TRUE(note->isHidden());
  EXPECT_EQ(find<QWidget>(&page, QStringLiteral("S18-body"))->graphicsEffect(), nullptr);
  EXPECT_EQ(find<StatCard>(&page, QStringLiteral("S18-02-recording"))->value(), QStringLiteral("2 / 3"));
  EXPECT_EQ(page.issueCount(), 0);

  // cluster.manage 없음 — 이 노드 역할만 + 이유
  denied_ << QStringLiteral("cluster.manage");
  page.reloadHealth();
  // 앞 단계에서 보낸 /cluster/status 응답이 늦게 와도 값을 되살리지 않는다
  ASSERT_TRUE(waitFor([&] { return value(&page, QStringLiteral("S18-02-cluster")) == QStringLiteral("Active"); }))
      << value(&page, QStringLiteral("S18-02-cluster")).toStdString();
  EXPECT_TRUE(find<StatCard>(&page, QStringLiteral("S18-02-cluster"))->detail().endsWith(QStringLiteral("상대 노드는 cluster.manage 필요")));
}

// [진단 패키지 내보내기] — system.config · 사유(필수) · 패키지 비밀번호(선택) → POST /system/diagnostics → 받은 패키지를 파일로.
// 서버 준비 중(404 · 501)이면 파일을 쓰지 않는다. 권한이 없으면 비활성 + 툴팁.
TEST_F(HealthScreensTest, HealthDiagnosticsPackage) {
  http_.route("GET", "/api/v1/system/health", [](const auto&) {
    return Response::json(200, {{"kcrypto_state", "APPROVED"}, {"cameras", 0}, {"recording", 0}, {"role", "active"}});
  });
  int status = 200;
  http_.route("POST", "/api/v1/system/diagnostics", [&status](const auto&) {
    if (status != 200) return Response::error(status, QStringLiteral("not_implemented"), QStringLiteral("없음"));
    return Response::json(200, {{"name", "nvr-diag.zip"}, {"content_b64", QByteArray("PK-package").toBase64().toStdString()}});
  });
  save_to_ = test::tempDataDir() + QStringLiteral("/package.bin");
  QFile::remove(save_to_);
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.now = [this] { return now_; };
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  d.can = [this](const QString& perm) { return !denied_.contains(perm); };
  d.save_path = [this](const QString& suggested) {
    suggested_ = suggested;
    return save_to_;
  };
  HealthPage page(d);
  auto* exp = find<QAbstractButton>(&page, QStringLiteral("S18-export"));
  ASSERT_TRUE(exp->isEnabled());
  exp->click();
  auto dialogs = page.findChildren<QDialog*>(QStringLiteral("S18-export-dialog"));
  ASSERT_EQ(dialogs.size(), 1);
  auto* ok = dialogs.last()->findChild<QPushButton*>(QStringLiteral("S18-export-dialog-ok"));
  EXPECT_FALSE(ok->isEnabled());  // 사유가 있어야
  dialogs.last()->findChild<QLineEdit*>(QStringLiteral("S18-export-dialog-reason"))->setText(QStringLiteral("공백 원인 분석"));
  dialogs.last()->findChild<QLineEdit*>(QStringLiteral("S18-export-dialog-password"))->setText(QStringLiteral("zip-pw"));
  ASSERT_TRUE(ok->isEnabled());
  ok->click();
  ASSERT_TRUE(waitFor([&] { return exp->property("result").toString() == QStringLiteral("saved"); }));
  const auto posts = http_.requests("POST", QStringLiteral("/api/v1/system/diagnostics"));
  ASSERT_EQ(posts.size(), 1);
  EXPECT_EQ(posts[0].json()["reason"], "공백 원인 분석");
  EXPECT_EQ(posts[0].json()["password"], "zip-pw");
  EXPECT_EQ(suggested_, QStringLiteral("nvr-diag.zip"));
  QFile f(save_to_);
  ASSERT_TRUE(f.open(QIODevice::ReadOnly));
  EXPECT_EQ(f.readAll(), QByteArray("PK-package"));
  f.close();
  EXPECT_TRUE(exp->isEnabled());

  // 서버 준비 중 — 파일을 쓰지 않는다. 비밀번호를 비우면 보내지 않는다.
  QFile::remove(save_to_);
  status = 501;
  exp->click();
  dialogs = page.findChildren<QDialog*>(QStringLiteral("S18-export-dialog"));
  dialogs.last()->findChild<QLineEdit*>(QStringLiteral("S18-export-dialog-reason"))->setText(QStringLiteral("재시도"));
  dialogs.last()->findChild<QPushButton*>(QStringLiteral("S18-export-dialog-ok"))->click();
  ASSERT_TRUE(waitFor([&] { return exp->property("result").toString() == QStringLiteral("fail"); }));
  EXPECT_FALSE(http_.requests("POST", QStringLiteral("/api/v1/system/diagnostics")).back().json().contains("password"));
  EXPECT_FALSE(QFile::exists(save_to_));

  // 권한 없음 — 비활성 + 툴팁, 창을 열지 않는다
  denied_ << QStringLiteral("system.config");
  HealthPage denied(d);
  auto* exp2 = find<QAbstractButton>(&denied, QStringLiteral("S18-export"));
  EXPECT_FALSE(exp2->isEnabled());
  EXPECT_EQ(exp2->toolTip(), QStringLiteral("권한: system.config 필요"));
  EXPECT_EQ(denied.askDiagnostics(), nullptr);
}

// 서버 응답 모양 그대로 — POST /system/diagnostics 는 패키지 바이트 그대로 · Content-Disposition 파일 이름
// (apps/nvr-server/src/app/diagnostics.cpp:109-113 — 비밀번호를 걸면 application/octet-stream 의 .zip.nvrdiag).
// 받은 바이트를 그대로 · 받은 이름으로 저장한다.
TEST_F(HealthScreensTest, HealthDiagnosticsPackageRawBytes) {
  http_.route("GET", "/api/v1/system/health", [](const auto&) {
    return Response::json(200, {{"kcrypto_state", "APPROVED"}, {"cameras", 0}, {"recording", 0}, {"role", "active"}});
  });
  const QByteArray pkg("PK\x03\x04\x00\x01zip-bytes\xff", 16);
  http_.route("POST", "/api/v1/system/diagnostics", [&pkg](const auto&) {
    Response r;
    r.headers = {{"Content-Type", "application/octet-stream"},
                 {"Content-Disposition", "attachment; filename=\"diagnostics-20261129T010203Z.zip.nvrdiag\""}};
    r.body = pkg;
    return r;
  });
  save_to_ = test::tempDataDir() + QStringLiteral("/package-raw.bin");
  QFile::remove(save_to_);
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.now = [this] { return now_; };
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  d.save_path = [this](const QString& suggested) {
    suggested_ = suggested;
    return save_to_;
  };
  HealthPage page(d);
  auto* exp = find<QAbstractButton>(&page, QStringLiteral("S18-export"));
  ASSERT_TRUE(exp->isEnabled());
  auto* dlg = page.askDiagnostics();
  ASSERT_NE(dlg, nullptr);
  dlg->findChild<QLineEdit*>(QStringLiteral("S18-export-dialog-reason"))->setText(QStringLiteral("공급사 전달"));
  dlg->findChild<QLineEdit*>(QStringLiteral("S18-export-dialog-password"))->setText(QStringLiteral("zip-pw"));
  dlg->findChild<QPushButton*>(QStringLiteral("S18-export-dialog-ok"))->click();
  ASSERT_TRUE(waitFor([&] { return !exp->property("result").toString().isEmpty(); }));
  EXPECT_EQ(exp->property("result").toString(), QStringLiteral("saved"));
  EXPECT_EQ(suggested_, QStringLiteral("diagnostics-20261129T010203Z.zip.nvrdiag"));
  QFile f(save_to_);
  ASSERT_TRUE(f.open(QIODevice::ReadOnly));
  EXPECT_EQ(f.readAll(), pkg);
}

// V8 · R21.7: S18-05 「서버 자체시험」 — system.config 또는 audit.view 가 있으면 [지금 실행](POST /system/selftest) · 결과(통과 ·
// 실패 항목 수 · 시각), 실패 항목은 이름과 사유를 툴팁에. 둘 다 없으면 줄 · 단추가 보이지 않는다(서버 403 에 기대지 않는다).
TEST_F(HealthScreensTest, HealthServerSelftest) {
  http_.route("GET", "/api/v1/system/health", [](const auto&) {
    return Response::json(200, {{"kcrypto_state", "APPROVED"}, {"cameras", 0}, {"recording", 0}, {"role", "active"}});
  });
  int status = 200;
  bool all_ok = false;
  const qint64 ts = 1'761'200'000'000'000LL;
  const QString at = ui::kit::formatTime(ts, ui::kit::TimeFormat::Time, kSeoul);
  http_.route("POST", "/api/v1/system/selftest", [&](const auto&) {
    if (status != 200) return Response::error(status, QStringLiteral("not_found"), QStringLiteral("자체시험을 쓸 수 없는 구성이다"));
    return Response::json(200, {{"ok", all_ok},
                                {"items", json::array({{{"name", "kcrypto"}, {"ok", true}, {"detail", "KAT 12/12"}},
                                                       {{"name", "audit"}, {"ok", all_ok}, {"detail", all_ok ? "" : "체인 끊김 seq 42"}},
                                                       {{"name", "auth"}, {"ok", true}, {"detail", ""}}})},
                                {"trigger", "manual"},
                                {"ts_us", ts}});
  });
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.now = [this] { return now_; };
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  d.can = [this](const QString& perm) { return !denied_.contains(perm); };
  HealthPage page(d);
  auto* run = find<QAbstractButton>(&page, QStringLiteral("S18-05-server-selftest-run"));
  auto* st = find<StatusText>(&page, QStringLiteral("S18-05-server-selftest"));
  ASSERT_NE(run, nullptr);
  ASSERT_NE(st, nullptr);
  EXPECT_FALSE(run->isHidden());
  EXPECT_FALSE(st->isHidden());
  ASSERT_TRUE(run->isEnabled());

  run->click();  // 실패 1건
  ASSERT_TRUE(waitFor([&] { return st->mark() == Mark::Bad; }));
  EXPECT_EQ(st->text(), QStringLiteral("실패 1/3 · %1").arg(at));
  EXPECT_TRUE(st->toolTip().contains(QStringLiteral("audit"))) << st->toolTip().toStdString();
  EXPECT_TRUE(st->toolTip().contains(QStringLiteral("체인 끊김 seq 42"))) << st->toolTip().toStdString();
  EXPECT_EQ(http_.requests("POST", QStringLiteral("/api/v1/system/selftest")).size(), 1);
  EXPECT_TRUE(run->isEnabled());

  all_ok = true;  // 모두 통과
  run->click();
  ASSERT_TRUE(waitFor([&] { return st->mark() == Mark::Ok; }));
  EXPECT_EQ(st->text(), QStringLiteral("통과 3/3 · %1").arg(at));

  status = 404;  // 이 구성에는 자체시험이 없다
  run->click();
  ASSERT_TRUE(waitFor([&] { return st->text().startsWith(QStringLiteral("이 구성에서는")); }));
  EXPECT_EQ(st->mark(), Mark::None);

  // audit.view 만 있어도 보인다
  denied_ << QStringLiteral("system.config");
  HealthPage auditor(d);
  EXPECT_FALSE(find<QAbstractButton>(&auditor, QStringLiteral("S18-05-server-selftest-run"))->isHidden());
  // 둘 다 없으면 줄 · 단추가 보이지 않는다
  denied_ << QStringLiteral("audit.view");
  HealthPage none(d);
  EXPECT_TRUE(find<QAbstractButton>(&none, QStringLiteral("S18-05-server-selftest-run"))->isHidden());
  EXPECT_TRUE(find<StatusText>(&none, QStringLiteral("S18-05-server-selftest"))->isHidden());
  EXPECT_TRUE(find<QLabel>(&none, QStringLiteral("S18-05-server-selftest-name"))->isHidden());
}

// spare 11 · R21.7: S18-05 「서버 자체시험」 은 열 때 GET /system/selftest 의 마지막 결과(last)를 보인다 — 시동 · 매일 검사도
// [지금 실행] 을 누르지 않고 본다(돌리지 않으므로 감사 없음). 계기가 시동 · 매일이면 끝에 적는다. 없으면(null) 안내 그대로.
TEST_F(HealthScreensTest, HealthServerSelftestShowsLastResult) {
  http_.route("GET", "/api/v1/system/health", [](const auto&) {
    return Response::json(200, {{"kcrypto_state", "APPROVED"}, {"cameras", 0}, {"recording", 0}, {"role", "active"}});
  });
  const qint64 ts = 1'761'200'000'000'000LL;
  const QString at = ui::kit::formatTime(ts, ui::kit::TimeFormat::Time, kSeoul);
  json last = {{"ok", false},
               {"items", json::array({{{"name", "kcrypto"}, {"ok", true}, {"detail", "KAT 12/12"}},
                                      {{"name", "audit"}, {"ok", false}, {"detail", "체인 끊김 seq 42"}},
                                      {{"name", "auth"}, {"ok", true}, {"detail", ""}}})},
               {"trigger", "daily"},
               {"ts_us", ts}};
  http_.route("GET", "/api/v1/system/selftest", [&](const auto&) {
    return Response::json(200, {{"last", last}, {"startup", nullptr}, {"daily", last}, {"manual", nullptr}});
  });
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.now = [this] { return now_; };
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  d.can = [this](const QString& perm) { return !denied_.contains(perm); };
  {
    HealthPage page(d);
    auto* st = find<StatusText>(&page, QStringLiteral("S18-05-server-selftest"));
    ASSERT_TRUE(waitFor([&] { return st->mark() == Mark::Bad; })) << st->text().toStdString();
    EXPECT_EQ(st->text(), QStringLiteral("실패 1/3 · %1 · 매일 검사").arg(at));
    EXPECT_TRUE(st->toolTip().contains(QStringLiteral("체인 끊김 seq 42")));
    EXPECT_TRUE(http_.requests("POST", QStringLiteral("/api/v1/system/selftest")).isEmpty());  // 읽기만 — 돌리지 않는다
  }
  // 아직 결과가 없으면(last null) 안내 그대로
  last = nullptr;
  {
    HealthPage page(d);
    ASSERT_TRUE(waitFor([&] { return http_.requests("GET", QStringLiteral("/api/v1/system/selftest")).size() >= 2; }));
    QTest::qWait(100);
    auto* st = find<StatusText>(&page, QStringLiteral("S18-05-server-selftest"));
    EXPECT_EQ(st->text(), QStringLiteral("지금 실행해 결과를 봅니다"));
    EXPECT_EQ(st->mark(), Mark::None);
  }
  // 권한이 없으면 읽지도 않는다
  denied_ << QStringLiteral("system.config") << QStringLiteral("audit.view");
  const auto before = http_.requests("GET", QStringLiteral("/api/v1/system/selftest")).size();
  {
    HealthPage page(d);
    QTest::qWait(200);
  }
  EXPECT_EQ(http_.requests("GET", QStringLiteral("/api/v1/system/selftest")).size(), before);
}

// S18-04 시각 오차 표 — 서버 끊김(흐림 효과)을 고른 뒤에도 줄이 겹치지 않는다(줄마다 아래로 차례, 글 높이만큼).
TEST_F(HealthScreensTest, HealthTimeRowsStayLaidOutWhenDimmed) {
  http_.route("GET", "/api/v1/system/health", [](const auto&) {
    return Response::json(200, {{"kcrypto_state", "APPROVED"}, {"cameras", 3}, {"recording", 3}, {"role", "active"},
                                {"clock", {{"synced", true}, {"offset_ms", 3}, {"source", "10.0.0.10"}, {"checked_us", 1}}}});
  });
  http_.route("GET", "/api/v1/recordings/timeline", [](const auto&) { return Response::json(200, {{"cameras", json::array()}}); });
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.now = [this] { return now_; };
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  HealthPage page(d);
  page.resize(1440, 900);
  page.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&page));
  ASSERT_TRUE(waitFor([&] { return find<QWidget>(&page, QStringLiteral("S18-04-row-1")) != nullptr; }));
  auto laidOut = [&] {
    QList<QWidget*> rows;
    for (const QString& n : {QStringLiteral("S18-04-server"), QStringLiteral("S18-04-row-0"), QStringLiteral("S18-04-row-1")}) {
      QWidget* w = find<QWidget>(&page, n);
      if (!w || !w->isVisible()) return false;
      rows << w;
    }
    for (int i = 0; i < rows.size(); ++i) {
      if (rows[i]->height() < rows[i]->fontMetrics().height()) return false;
      if (i > 0 && rows[i]->geometry().top() < rows[i - 1]->geometry().bottom()) return false;
    }
    return true;
  };
  ASSERT_TRUE(waitFor(laidOut));
  for (const char* view : {"S18-view-stale", "S18-view-crypto", "S18-view-stale", "S18-view-now"}) {
    find<QAbstractButton>(&page, QString::fromLatin1(view))->click();
    page.reloadIntegrity();  // 흐린 채로 표를 다시 채운다
    ASSERT_TRUE(waitFor([&] { return find<QWidget>(&page, QStringLiteral("S18-04-row-1")) != nullptr; }));
    EXPECT_TRUE(waitFor(laidOut)) << view;
  }
  page.hide();
}

TEST(HealthInstall, RegistersWorkspaceToolWindowAndIntents) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installHealth(ctx);
  EXPECT_TRUE(host.hasIntent(QStringLiteral("camera.diagnose")));
  EXPECT_TRUE(host.hasIntent(QStringLiteral("system.health")));
  auto* page = window.findChild<DiagnosticsPage*>(QStringLiteral("S7"));
  ASSERT_NE(page, nullptr);

  host.invoke(QStringLiteral("camera.diagnose"), {{QStringLiteral("camera"), QStringLiteral("cam9")}});
  EXPECT_EQ(window.workspace(), Workspace::Diagnostics);

  EXPECT_EQ(window.toolWindow(QStringLiteral("health")), nullptr);  // 처음 열 때 만든다
  host.invoke(QStringLiteral("system.health"));
  QWidget* tool = window.toolWindow(QStringLiteral("health"));
  ASSERT_NE(tool, nullptr);
  EXPECT_NE(tool->findChild<HealthPage*>(QStringLiteral("S18")), nullptr);
  // "창 › 시스템 상태"(host->addToolWindow)
  EXPECT_EQ(host.menuActions(QStringLiteral("창")), QStringList{screens::ScreenHost::toolWindowActionId(QStringLiteral("health"))});
  tool->close();
}

// U-046 ui S18(나): /system/health 에 volumes 가 없으면(지금 서버) storage.manage 일 때 GET /storage/volumes 로 저장 카드 —
// 가장 찬 볼륨의 사용률. 권한이 없으면 묻지 않고 「서버 준비 중」 그대로. health 에 volumes 가 오면(core2) 그것을 먼저 쓴다.
TEST_F(HealthScreensTest, StorageCardFallsBackToStorageVolumes) {
  bool with_volumes = false;
  http_.route("GET", "/api/v1/system/health", [&](const auto&) {
    json h = {{"kcrypto_state", "APPROVED"}, {"cameras", 1}, {"recording", 1}, {"role", "active"}, {"epoch", 1}};
    if (with_volumes) h["volumes"] = json::array({{{"path", "D:/rec"}, {"percent", 40}}});
    return Response::json(200, h);
  });
  http_.route("GET", "/api/v1/storage/volumes", [](const auto&) {
    return Response::json(200, {{"items", json::array({{{"id", "v0"}, {"path", "E:/nvr"}, {"role", "record"}, {"state", "online"},
                                                         {"total_bytes", 1000}, {"free_bytes", 300}, {"free_pct", 30}},
                                                        {{"id", "v1"}, {"path", "F:/nvr"}, {"role", "record"}, {"state", "online"},
                                                         {"total_bytes", 1000}, {"free_bytes", 900}, {"free_pct", 90}}})}});
  });
  QStringList denied;
  HealthPage::Deps d;
  d.rest = &rest_;
  d.zone = kSeoul;
  d.lives = [](const QString&) { return std::vector<LiveTap>{}; };
  d.sample_local = false;
  d.can = [&](const QString& perm) { return !denied.contains(perm); };
  {
    HealthPage page(d);
    page.reload();
    ASSERT_TRUE(waitFor([&] { return value(&page, QStringLiteral("S18-02-storage")) == QStringLiteral("70%"); }));
    EXPECT_TRUE(find<StatCard>(&page, QStringLiteral("S18-02-storage"))->detail().contains(QStringLiteral("E:/nvr")));
  }
  // 권한 없음 — 묻지 않는다
  const qsizetype asked = http_.requests("GET", "/api/v1/storage/volumes").size();
  denied << QStringLiteral("storage.manage");
  {
    HealthPage page(d);
    page.reload();
    ASSERT_TRUE(waitFor([&] { return find<ui::kit::ScreenState>(&page, QStringLiteral("S18-02-state"))->state() == SState::Ready; }));
    QTest::qWait(300);
    EXPECT_EQ(value(&page, QStringLiteral("S18-02-storage")), QStringLiteral("—"));
    EXPECT_EQ(http_.requests("GET", "/api/v1/storage/volumes").size(), asked);
  }
  // health 에 volumes 가 오면 그것(권한과 상관없이)
  with_volumes = true;
  {
    HealthPage page(d);
    page.reload();
    ASSERT_TRUE(waitFor([&] { return value(&page, QStringLiteral("S18-02-storage")) == QStringLiteral("40%"); }));
    EXPECT_EQ(http_.requests("GET", "/api/v1/storage/volumes").size(), asked);
  }
}

// 리뷰2 20ba M1: 시스템 상태 페이지는 앱 동안 하나 — 세션이 바뀌면 서버 자체시험 줄의 보임을 그 사용자 권한으로 다시 정하고,
// 앞 사용자의 결과(실패 사유 툴팁)를 남기지 않는다. 결과 글은 서식으로 해석하지 않는다(PlainText).
TEST(HealthInstall, ServerSelftestFollowsSession) {
  test::tempDataDir();
  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  json permissions = json::array({"system.config"});
  std::string user = "admin1";
  http.route("POST", QStringLiteral("/api/v1/auth/login"), [&](const FakeHttpServer::Request&) {
    return Response::json(200, {{"token", "tok"},
                                {"user", {{"id", "u-" + user}, {"username", user}}},
                                {"permissions", permissions},
                                {"cluster", {{"nodes", json::array({{{"id", "A"},
                                                                     {"url", http.url().toString().toStdString()},
                                                                     {"media", "tls://127.0.0.1:1"},
                                                                     {"role", "active"}}})}}}});
  });
  http.route("GET", QStringLiteral("/api/v1/events/stream"), [](const FakeHttpServer::Request&) { return Response::sseStream(); });
  http.route("POST", QStringLiteral("/api/v1/system/selftest"), [](const auto&) {
    return Response::json(200, {{"ok", false},
                                {"items", json::array({{{"name", "audit"}, {"ok", false}, {"detail", "체인 끊김 seq 42"}}})},
                                {"trigger", "manual"},
                                {"ts_us", 1'761'200'000'000'000LL}});
  });
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installHealth(ctx);
  const auto login = [&] {
    session.login({http.url().toString()}, QString::fromStdString(user), QStringLiteral("pw"));
    return waitFor([&] { return session.state() == net::SessionManager::State::Online; });
  };
  ASSERT_TRUE(login());
  host.invoke(QStringLiteral("system.health"));
  auto* page = window.toolWindow(QStringLiteral("health"))->findChild<HealthPage*>(QStringLiteral("S18"));
  ASSERT_NE(page, nullptr);
  auto* run = page->findChild<QAbstractButton*>(QStringLiteral("S18-05-server-selftest-run"));
  auto* st = page->findChild<StatusText*>(QStringLiteral("S18-05-server-selftest"));
  ASSERT_TRUE(run && st);
  EXPECT_EQ(st->label()->textFormat(), Qt::PlainText);
  ASSERT_FALSE(run->isHidden());
  run->click();
  ASSERT_TRUE(waitFor([&] { return st->mark() == Mark::Bad; }));
  ASSERT_TRUE(st->toolTip().contains(QStringLiteral("체인 끊김")));

  // 로그아웃 → 권한 없는 사용자: 줄이 숨고 앞 결과가 남지 않는다
  session.logout();
  EXPECT_TRUE(run->isHidden());
  EXPECT_TRUE(st->toolTip().isEmpty());
  EXPECT_FALSE(st->text().contains(QStringLiteral("실패")));
  permissions = json::array({"live.view"});
  user = "operator1";
  ASSERT_TRUE(login());
  EXPECT_TRUE(run->isHidden());
  EXPECT_TRUE(st->isHidden());
  EXPECT_TRUE(st->toolTip().isEmpty());

  // 다음 관리자(audit.view): 줄이 다시 보이고 결과는 비어 있다
  session.logout();
  permissions = json::array({"audit.view"});
  user = "auditor1";
  ASSERT_TRUE(login());
  EXPECT_FALSE(run->isHidden());
  EXPECT_FALSE(st->isHidden());
  EXPECT_EQ(st->mark(), Mark::None);
  EXPECT_TRUE(st->toolTip().isEmpty());
  window.toolWindow(QStringLiteral("health"))->close();
}
