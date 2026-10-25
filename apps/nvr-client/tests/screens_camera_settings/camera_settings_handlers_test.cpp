// 와이어프레임 DCLogic 핸들러 대조 시험(offscreen) — CameraSettings.dc.html 33개 · Privacy.dc.html 14개 onClick 이
// 화면에서 같은 상태 전환을 하는지 본다. 핸들러 이름은 docs/designs/fidelity/s10-camera.md 의 대조표와 같다.
// 서버에 아직 없는 계약 필드(allow_basic_auth · fast_start · ladder_large_record · audio_policy · privacy_masks.live_unmask
// · resolution_review · GET /storage/event-targets)는 가짜 서버(listen(0))가 계약 모양으로 돌려준다.
#include <QAbstractButton>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QToolButton>
#include <gtest/gtest.h>

#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/camera_settings/camera_settings_page.h"
#include "screens/camera_settings/mask_canvas.h"
#include "screens/camera_settings/privacy_page.h"
#include "screens/camera_settings/schedule_grid.h"
#include "screens/camera_settings/settings_widgets.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/screen_state.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::camera_settings;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

json cam(const char* id, const char* name) {
  return {{"id", id},
          {"name", name},
          {"host", "192.168.10.21"},
          {"http_port", 80},
          {"username", "admin"},
          {"model", "XNP-6400"},
          {"region_id", "r2"},
          {"rtsp_transport", "tcp"},
          {"record_profile", "p1"},
          {"live_profile", "p3"},
          {"allow_basic_auth", false},
          {"fast_start", true},
          {"ladder_large_record", true},
          {"site_type", "public"},
          {"audio_policy", "disabled"},
          {"media_profiles",
           {{{"token", "p1"}, {"codec", "H.265"}, {"width", 2560}, {"height", 1440}, {"fps", 20}, {"bitrate_kbps", 4096}, {"gov", 20}},
            {{"token", "p3"}, {"codec", "H.264"}, {"width", 640}, {"height", 360}, {"fps", 15}, {"bitrate_kbps", 768}, {"gov", 15}}}},
          {"groups", {"g1"}},
          {"capabilities", {{"ptz", {{"supported", true}, {"presets", {{{"token", "1"}, {"name", "정문 전경"}}, {{"token", "2"}, {"name", "차단기"}}}}}}}},
          {"privacy_masks",
           {{"masks",
             {{{"id", "m1"}, {"name", "마스크 1 · 인접 주택 창문"}, {"kind", "rect"}, {"points", {{0.0, 0.0}, {0.2, 0.0}, {0.2, 0.3}, {0.0, 0.3}}}},
              {{"id", "m2"}, {"name", "마스크 2 · 경비실 내부"}, {"kind", "polygon"}, {"points", {{0.8, 0.3}, {1.0, 0.3}, {1.0, 0.6}, {0.8, 0.6}}}}}},
            {"scopes", {{"live", true}, {"playback", true}, {"export", true}}},
            {"burn_in", false},
            {"live_unmask", false},
            {"resolution_review", {{"from", "2560×1440"}, {"to", "1920×1080"}}}}},
          {"ptz_limits", {{"pan", {-60, 75}}, {"tilt", {-60, -5}}, {"home_return_s", 120}, {"presets", nullptr}}},
          {"recording",
           {{"mode", "schedule"},
            {"schedule", nullptr},
            {"segment_seconds", 4},
            {"pre_event_s", 5},
            {"post_event_s", 10},
            {"retention_days", 30},
            {"cipher_suite", "ARIA256-GCM"},
            {"dual_record", true},
            {"event_storage", "archive-01"}}}};
}

class Handlers : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    cams_["a"] = cam("a", "정문 PTZ-01");
    cams_["b"] = cam("b", "BulletCam1");
    http_.route("GET", "/api/v1/cameras", [this](const auto&) { return Response::json(200, json::array({cams_["a"], cams_["b"]})); });
    for (const char* id : {"a", "b"}) {
      const std::string sid = id;
      http_.route("GET", QStringLiteral("/api/v1/cameras/%1").arg(id), [this, sid](const auto&) { return Response::json(200, cams_[sid]); });
      http_.route("PUT", QStringLiteral("/api/v1/cameras/%1").arg(id), [this, sid](const FakeHttpServer::Request& req) {
        json patch = req.json();
        if (patch.contains("audio_policy") && cams_[sid]["site_type"] == "public" && patch.value("site_type", "") != "non_public")
          return Response::error(400, QStringLiteral("audio_forbidden_public"), QStringLiteral("공개 장소"));
        patch.erase("reason");
        patch.erase("current_password");
        cams_[sid].update(patch);
        return Response::json(200, cams_[sid]);
      });
      http_.route("PUT", QStringLiteral("/api/v1/cameras/%1/recording").arg(id), [this, sid](const FakeHttpServer::Request& req) {
        cams_[sid]["recording"].update(req.json());
        return Response::json(200, cams_[sid]["recording"]);
      });
    }
    http_.route("GET", "/api/v1/groups/g1", [](const auto&) {
      return Response::json(200, {{"id", "g1"}, {"name", "Group1"}, {"members", {"a", "b"}}});
    });
    http_.route("GET", "/api/v1/regions", [](const auto&) {
      return Response::json(200, json::array({{{"id", "r1"}, {"name", "본관동"}, {"parent_id", nullptr}},
                                              {{"id", "r2"}, {"name", "정문"}, {"parent_id", "r1"}}}));
    });
    http_.route("GET", "/api/v1/storage/event-targets", [](const auto&) {
      return Response::json(200, json::array({{{"id", "archive-01"}, {"kind", "remote"}, {"name", "archive-01"}, {"address", "10.0.0.30"},
                                               {"pending", 37}, {"state", "retrying"}},
                                              {{"id", "evt-local-1"}, {"kind", "local"}, {"name", "E:\\events"}},
                                              {{"id", "none"}, {"kind", "none"}}}));
    });
    http_.route(
        "GET", "/api/v1/audit",
        [](const auto&) {
          return Response::json(200, json::array({{{"ts_us", 1761113400000000LL}, {"username", "lee.security"}, {"action", "unmask"}}}));
        },
        true);
    rest_.setBaseUrl(http_.url());
  }

  std::unique_ptr<CameraSettingsPage> settings(net::SessionManager* session = nullptr,
                                               CameraSettingsPage::LinkCheck can_open = {}) {
    auto p = std::make_unique<CameraSettingsPage>(CameraSettingsPage::Deps{&rest_, session, std::move(can_open)});
    p->resize(1440, 860);
    p->show();
    EXPECT_TRUE(waitFor([&] { return p->base().contains("id"); }));
    // 대상 목록 · 지역까지 받았다
    EXPECT_TRUE(waitFor([&] { return find<QComboBox>(p.get(), QStringLiteral("S10-08-target"))->count() == 3; }));
    return p;
  }

  std::unique_ptr<PrivacyPage> privacy(PrivacyPage::LinkCheck can_open = {}) {
    auto p = std::make_unique<PrivacyPage>(PrivacyPage::Deps{&rest_, nullptr, nullptr, std::move(can_open)});
    p->resize(1440, 860);
    p->show();
    EXPECT_TRUE(waitFor([&] { return find<ui::kit::ScreenState>(p.get(), QStringLiteral("S22-state"))->state() == SState::Ready; }));
    return p;
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static void click(QWidget* root, const QString& name) {
    auto* b = find<QAbstractButton>(root, name);
    ASSERT_NE(b, nullptr);
    ASSERT_TRUE(b->isEnabled()) << name.toStdString();
    QTest::mouseClick(b, Qt::LeftButton);
  }
  static QString text(QWidget* root, const QString& name) { return find<QLabel>(root, name)->text(); }
  static QString saveState(QWidget* root, const QString& name) { return find<QLabel>(root, name)->property("saveState").toString(); }

  FakeHttpServer http_;
  net::RestClient rest_;
  std::map<std::string, json> cams_;
};

}  // namespace

// ---------------------------------------------------------------- S10 CameraSettings.dc.html

// n.pick(카메라 · 시스템 메뉴) — 스트림 · 녹화 ↔ 보안 · 계정 묶음 전환, 그 밖은 다른 화면으로
TEST_F(Handlers, S10NavPickSwitchesSectionOrOpensScreen) {
  auto p = settings();
  QSignalSpy intents(p.get(), &CameraSettingsPage::intentRequested);
  QSignalSpy privacy(p.get(), &CameraSettingsPage::privacyRequested);
  EXPECT_EQ(p->section(), QStringLiteral("stream"));
  EXPECT_TRUE(find(p.get(), QStringLiteral("S10-stream"))->isVisible());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-nav-stream"))->property("current").toBool());
  click(p.get(), QStringLiteral("S10-nav-sec"));
  EXPECT_EQ(p->section(), QStringLiteral("sec"));
  EXPECT_FALSE(find(p.get(), QStringLiteral("S10-stream"))->isVisible());
  EXPECT_TRUE(find(p.get(), QStringLiteral("S10-sec"))->isVisible());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-nav-sec"))->property("current").toBool());
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-nav-stream"))->property("current").toBool());
  click(p.get(), QStringLiteral("S10-nav-stream"));
  EXPECT_TRUE(find(p.get(), QStringLiteral("S10-stream"))->isVisible());
  // 다른 화면: PTZ · 마스킹(이 카메라) · 진단 · 저장소
  click(p.get(), QStringLiteral("S10-nav-privacy"));
  ASSERT_EQ(privacy.size(), 1);
  EXPECT_EQ(privacy.front().front().toString(), QStringLiteral("a"));
  click(p.get(), QStringLiteral("S10-nav-diag"));
  click(p.get(), QStringLiteral("S10-nav-storage"));
  ASSERT_EQ(intents.size(), 2);
  EXPECT_EQ(intents[0][0].toString(), QStringLiteral("camera.diagnose"));
  EXPECT_EQ(intents[1][1].toMap().value(QStringLiteral("page")).toString(), QStringLiteral("storage"));
  EXPECT_EQ(p->section(), QStringLiteral("stream"));  // 다른 화면으로 가도 이 페이지 묶음은 그대로
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-nav-video"))->isEnabled());  // 영상: 서버 준비 중
  // 경로: 지역(GET /regions) 이름
  ASSERT_TRUE(waitFor([&] { return text(p.get(), QStringLiteral("S10-path")) == QStringLiteral("설정 › 카메라 › 본관동 › 정문 ›"); }));
}

// toggleBasic — 경고 띠 · 라벨 · 인증 방식 · 변경됨 · 저장 본문
TEST_F(Handlers, S10ToggleBasicWarnsAndSaves) {
  auto p = settings();
  p->setSection(QStringLiteral("sec"));
  EXPECT_FALSE(find(p.get(), QStringLiteral("S10-sec-warn"))->isVisible());
  EXPECT_EQ(text(p.get(), QStringLiteral("S10-sec-basic-label")), QStringLiteral("꺼짐 · 기본"));
  click(p.get(), QStringLiteral("S10-sec-basic"));
  EXPECT_TRUE(find(p.get(), QStringLiteral("S10-sec-warn"))->isVisible());
  EXPECT_EQ(text(p.get(), QStringLiteral("S10-sec-basic-label")), QStringLiteral("⚠ 허용 · 평문 자격 증명"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S10-sec-auth")), QStringLiteral("Digest · Basic"));
  EXPECT_TRUE(find(p.get(), QStringLiteral("S10-sec-changed"))->isVisible());
  EXPECT_EQ(text(p.get(), QStringLiteral("S10-status")), QStringLiteral("● 저장 안 됨 · 1"));
  click(p.get(), QStringLiteral("S10-save"));
  ASSERT_TRUE(waitFor([&] { return saveState(p.get(), QStringLiteral("S10-status")) == QStringLiteral("saved"); }));
  EXPECT_EQ(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).front().json(), json({{"allow_basic_auth", true}}));
  EXPECT_TRUE(find(p.get(), QStringLiteral("S10-sec-warn"))->isVisible());  // 저장 뒤에도 허용이면 경고는 남는다
}

// 계약 필드가 서버 응답에 없으면 스위치는 잠긴다(서버 준비 중)
TEST_F(Handlers, S10SwitchesLockWhenServerLacksField) {
  cams_["a"].erase("allow_basic_auth");
  cams_["a"].erase("fast_start");
  auto p = settings();
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-sec-basic"))->isEnabled());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-sec-basic"))->toolTip().contains(QStringLiteral("서버 준비 중")));
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-03-fast"))->isEnabled());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-03-ladder"))->isEnabled());
}

// toggleLadder · toggleFast · t.pick(전송) · segDown · segUp(1~60 경계)
TEST_F(Handlers, S10ChannelSwitchesTransportAndSegmentSteps) {
  auto p = settings();
  click(p.get(), QStringLiteral("S10-03-ladder"));
  click(p.get(), QStringLiteral("S10-03-fast"));
  EXPECT_EQ(p->draft()["ladder_large_record"], false);
  EXPECT_EQ(p->draft()["fast_start"], false);
  click(p.get(), QStringLiteral("S10-03-udp"));
  EXPECT_EQ(p->draft()["rtsp_transport"], "udp");
  EXPECT_TRUE(find(p.get(), QStringLiteral("S10-02-changed"))->isVisible());
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-03-multicast"))->isEnabled());  // 계약은 tcp · udp 만
  click(p.get(), QStringLiteral("S10-03-tcp"));
  EXPECT_EQ(p->draft()["rtsp_transport"], "tcp");

  click(p.get(), QStringLiteral("S10-05-p1"));
  click(p.get(), QStringLiteral("S10-05-down"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S10-05-value")), QStringLiteral("1초"));
  click(p.get(), QStringLiteral("S10-05-p60"));
  click(p.get(), QStringLiteral("S10-05-up"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S10-05-value")), QStringLiteral("60초"));
  click(p.get(), QStringLiteral("S10-05-down"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S10-05-value")), QStringLiteral("59초"));
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-05-p60"))->isEnabled());
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-05-p60"))->isChecked());
  // revert = 모두 기준으로
  click(p.get(), QStringLiteral("S10-revert"));
  EXPECT_EQ(p->dirtyCount(), 0);
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-03-ladder"))->isChecked());
  EXPECT_EQ(text(p.get(), QStringLiteral("S10-05-value")), QStringLiteral("4초"));
}

// openGroup · closeDlg · confirmGroup · cancelGroup
TEST_F(Handlers, S10GroupDialogCancelConfirmAndCancelPending) {
  auto p = settings();
  ASSERT_TRUE(waitFor([&] { return find<QPushButton>(p.get(), QStringLiteral("S10-05-group"))->isEnabled(); }));
  click(p.get(), QStringLiteral("S10-05-p6"));
  click(p.get(), QStringLiteral("S10-05-group"));
  auto* dlg = p->findChild<QDialog*>(QStringLiteral("S10-05-dialog"));
  ASSERT_NE(dlg, nullptr);
  click(dlg, QStringLiteral("S10-05-dialog-cancel"));  // closeDlg
  EXPECT_FALSE(p->groupPending());
  dlg = p->askGroupApply();  // [그룹에 적용…] 과 같은 동작
  ASSERT_NE(dlg, nullptr);
  click(dlg, QStringLiteral("S10-05-dialog-apply"));  // confirmGroup
  EXPECT_TRUE(p->groupPending());
  EXPECT_FALSE(find(p.get(), QStringLiteral("S10-05-group"))->isVisible());
  EXPECT_TRUE(find(p.get(), QStringLiteral("S10-05-group-pending"))->isVisible());
  click(p.get(), QStringLiteral("S10-05-group-cancel"));  // cancelGroup
  EXPECT_FALSE(p->groupPending());
  EXPECT_TRUE(find(p.get(), QStringLiteral("S10-05-group"))->isVisible());
  EXPECT_EQ(p->dirtyCount(), 1);  // 세그먼트 6초만 남는다
}

// m.pick(연속 · 스케줄 · 이벤트만 · 끄기) · 끄기 확인 창 closeDlg · br.pick · c.paint
TEST_F(Handlers, S10ModesBrushesAndOffDialogCancel) {
  auto p = settings();
  auto* grid = find<ScheduleGrid>(p.get(), QStringLiteral("S10-04-grid"));
  EXPECT_TRUE(grid->editable());  // 스케줄 모드
  click(p.get(), QStringLiteral("S10-04-brush-e"));
  QTest::mouseClick(grid, Qt::LeftButton, {}, grid->cellCenter(2, 10));
  EXPECT_EQ(scheduleFromJson(p->draft()["recording"]["schedule"]).at(2, 10), kEvent);
  click(p.get(), QStringLiteral("S10-04-event"));
  EXPECT_EQ(p->draft()["recording"]["mode"], "event");
  EXPECT_FALSE(grid->editable());
  EXPECT_TRUE(find(p.get(), QStringLiteral("S10-04-note"))->isVisible());  // "스케줄 모드에서만 적용"
  click(p.get(), QStringLiteral("S10-04-continuous"));
  EXPECT_EQ(p->draft()["recording"]["mode"], "continuous");
  click(p.get(), QStringLiteral("S10-04-off"));
  auto* off = p->findChild<ui::kit::DangerConfirm*>(QStringLiteral("S10-04-off"));
  ASSERT_NE(off, nullptr);
  QTest::mouseClick(off->cancelButton(), Qt::LeftButton);  // closeDlg
  EXPECT_EQ(p->draft()["recording"]["mode"], "continuous");
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-04-continuous"))->isChecked());
  EXPECT_FALSE(text(p.get(), QStringLiteral("S10-head-rec")).startsWith(QStringLiteral("○ 녹화 꺼짐")));
}

// toggleDual — 라벨 · 합계 사용량(실측 비트레이트 없으면 —)
TEST_F(Handlers, S10ToggleDualChangesLabel) {
  auto p = settings();
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-07-dual"))->isChecked());
  EXPECT_EQ(text(p.get(), QStringLiteral("S10-07-dual-label")), QStringLiteral("대기 노드도 녹화 · 세션 +1"));
  click(p.get(), QStringLiteral("S10-07-dual"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S10-07-dual-label")), QStringLiteral("꺼짐 · 전환 시 공백 가능"));
  EXPECT_TRUE(find(p.get(), QStringLiteral("S10-07-changed"))->isVisible());
  EXPECT_EQ(p->draft()["recording"]["dual_record"], false);
}

// openAudio · 요청 보내기(근거 · 사유 · 비밀번호 재확인) · closeDlg
TEST_F(Handlers, S10AudioUnlockRequestSendsBasis) {
  auto p = settings();
  click(p.get(), QStringLiteral("S10-06-audio"));
  auto* dlg = p->findChild<QDialog*>(QStringLiteral("S10-06-dialog"));
  ASSERT_NE(dlg, nullptr);
  auto* send = find<QPushButton>(dlg, QStringLiteral("S10-06-send"));
  EXPECT_FALSE(send->isEnabled());
  find<QLineEdit>(dlg, QStringLiteral("S10-06-reason"))->setText(QStringLiteral("DOC-17 · interview room"));
  EXPECT_FALSE(send->isEnabled());
  find<QLineEdit>(dlg, QStringLiteral("S10-06-password"))->setText(QStringLiteral("pw"));
  ASSERT_TRUE(send->isEnabled());
  find<QComboBox>(dlg, QStringLiteral("S10-06-basis"))->setCurrentIndex(1);
  QSignalSpy notices(p.get(), &CameraSettingsPage::notice);
  QTest::mouseClick(send, Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return notices.size() == 1; }));
  const json body = http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).front().json();
  EXPECT_EQ(body["site_type"], "non_public");
  EXPECT_EQ(body["audio_policy"], "live_and_record");
  EXPECT_EQ(body["audio_basis"]["ground"], "law");
  EXPECT_EQ(body["audio_basis"]["doc_ref"], "DOC-17");
  EXPECT_EQ(body["current_password"], "pw");
  // 잠김(자물쇠 아이콘 + "잠김") → 해제됨(아이콘 없이 ▲ + 글)
  ASSERT_TRUE(waitFor([&] { return text(p.get(), QStringLiteral("S10-06-audio-lock")) == QStringLiteral("▲ 녹음 · 청취 허용"); }));
  EXPECT_FALSE(find(p.get(), QStringLiteral("S10-06-audio-lock"))->property("glyph").toBool());

  // closeDlg: 취소하면 아무것도 보내지 않는다
  http_.clearRequests();
  ASSERT_TRUE(waitFor([&] { return find<QPushButton>(p.get(), QStringLiteral("S10-06-audio"))->isEnabled(); }));
  dlg = p->askAudioUnlock();  // [해제 요청…] 과 같은 동작
  ASSERT_NE(dlg, nullptr);
  click(dlg, QStringLiteral("S10-06-cancel"));
  EXPECT_TRUE(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).isEmpty());
}

// 이벤트 저장 대상 · 업로드 대기 링크(▲ 업로드 대기 37 · 재시도 중)
TEST_F(Handlers, S10EventTargetsAndPendingLink) {
  auto p = settings();
  auto* box = find<QComboBox>(p.get(), QStringLiteral("S10-08-target"));
  EXPECT_EQ(box->currentText(), QStringLiteral("원격 · archive-01 (10.0.0.30)"));
  auto* pending = find<QPushButton>(p.get(), QStringLiteral("S10-08-pending"));
  EXPECT_TRUE(pending->isVisible());
  EXPECT_EQ(pending->text(), QStringLiteral("▲ 업로드 대기 37 · 재시도 중"));
  QSignalSpy intents(p.get(), &CameraSettingsPage::intentRequested);
  QTest::mouseClick(pending, Qt::LeftButton);
  ASSERT_EQ(intents.size(), 1);
  EXPECT_EQ(intents.front()[1].toMap().value(QStringLiteral("page")).toString(), QStringLiteral("storage"));
  box->setCurrentIndex(box->findData(QStringLiteral("evt-local-1")));
  EXPECT_EQ(p->draft()["recording"]["event_storage"], "evt-local-1");
  EXPECT_FALSE(pending->isVisible());
  EXPECT_EQ(p->dirtyCount(), 1);
}

// openReplace · closeDlg(취소)
TEST_F(Handlers, S10ReplaceDialogCancel) {
  auto p = settings();
  click(p.get(), QStringLiteral("S10-10"));
  auto* dlg = p->findChild<QDialog*>(QStringLiteral("S10-10-dialog"));
  ASSERT_NE(dlg, nullptr);
  EXPECT_TRUE(dlg->isVisible());
  click(dlg, QStringLiteral("S10-10-cancel"));
  EXPECT_FALSE(dlg->isVisible());
  EXPECT_TRUE(http_.requests("POST", QStringLiteral("/api/v1/cameras/a/replace")).isEmpty());
}

// 권한 없음(camera.manage) — 읽기 전용 · 비활성 + 권한 툴팁
TEST_F(Handlers, S10ReadOnlyWithoutPermission) {
  net::SessionManager session;  // 로그인 전 = 권한 없음
  auto p = settings(&session);
  EXPECT_TRUE(p->readOnly());
  EXPECT_EQ(saveState(p.get(), QStringLiteral("S10-status")), QStringLiteral("readonly"));
  auto* basic = find<QAbstractButton>(p.get(), QStringLiteral("S10-sec-basic"));
  EXPECT_FALSE(basic->isEnabled());
  EXPECT_TRUE(basic->toolTip().contains(QStringLiteral("camera.manage")));
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-05-up"))->isEnabled());
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-06-audio"))->isEnabled());
  EXPECT_EQ(p->askAudioUnlock(), nullptr);
}

// 서버 전환 중(화면 상태) — 칸 잠김 + 툴팁, 그동안 누른 저장은 전환이 끝나면 한 번 보낸다
TEST_F(Handlers, S10ServerSwitchingLocksAndResendsSave) {
  auto p = settings();
  click(p.get(), QStringLiteral("S10-05-p6"));
  ASSERT_EQ(p->dirtyCount(), 1);
  p->setServerSwitching(true);
  EXPECT_EQ(saveState(p.get(), QStringLiteral("S10-status")), QStringLiteral("locked"));
  auto* up = find<QAbstractButton>(p.get(), QStringLiteral("S10-05-up"));
  EXPECT_FALSE(up->isEnabled());
  EXPECT_TRUE(up->toolTip().contains(QStringLiteral("서버 전환 중")));
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-03-fast"))->isEnabled());
  EXPECT_FALSE(find<QComboBox>(p.get(), QStringLiteral("S10-camera"))->isEnabled());
  click(p.get(), QStringLiteral("S10-save"));  // 전환 중에도 눌러 둘 수 있다
  EXPECT_EQ(saveState(p.get(), QStringLiteral("S10-status")), QStringLiteral("queued"));
  EXPECT_TRUE(p->resendPending());
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-save"))->isEnabled());
  EXPECT_TRUE(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).isEmpty());
  p->setServerSwitching(false);  // 전환 끝 → 다시 보냄
  ASSERT_TRUE(waitFor([&] { return saveState(p.get(), QStringLiteral("S10-status")) == QStringLiteral("saved"); }));
  EXPECT_EQ(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).size(), 1);
  EXPECT_TRUE(up->isEnabled());
  EXPECT_FALSE(up->toolTip().contains(QStringLiteral("서버 전환 중")));
  EXPECT_FALSE(p->resendPending());
}

// 등록되지 않은 화면으로 가는 메뉴 · 링크는 비활성 + 툴팁(화면 준비 중), 등록된 것은 그대로 연다
TEST_F(Handlers, S10NavLinksDisabledWhenScreenMissing) {
  auto p = settings(nullptr, [](const QString& intent, const QVariantMap& args) {
    if (intent != QLatin1String("settings.open")) return true;
    return args.value(QStringLiteral("page")).toString() == QLatin1String("roles");
  });
  auto* storage = find<QAbstractButton>(p.get(), QStringLiteral("S10-nav-storage"));
  EXPECT_FALSE(storage->isEnabled());
  EXPECT_TRUE(storage->toolTip().contains(QStringLiteral("storage")));
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-nav-cluster"))->isEnabled());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-nav-roles"))->isEnabled());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-nav-diag"))->isEnabled());
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S10-nav-video"))->isEnabled());  // 서버 준비 중은 그대로
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-nav-video"))->toolTip().contains(QStringLiteral("서버 준비 중")));
  auto* pending = find<QPushButton>(p.get(), QStringLiteral("S10-08-pending"));
  EXPECT_TRUE(pending->isVisible());
  EXPECT_FALSE(pending->isEnabled());  // 업로드 대기 → 저장소 페이지가 없다
  QSignalSpy intents(p.get(), &CameraSettingsPage::intentRequested);
  click(p.get(), QStringLiteral("S10-nav-roles"));
  ASSERT_EQ(intents.size(), 1);
  EXPECT_EQ(intents.front()[1].toMap().value(QStringLiteral("page")).toString(), QStringLiteral("roles"));
}

// ---------------------------------------------------------------- S22 Privacy.dc.html

// 서버 전환 중 — 칸 · 캔버스 잠김, 저장은 전환 뒤 보냄
TEST_F(Handlers, S22ServerSwitchingQueuesSave) {
  auto p = privacy();
  click(p.get(), QStringLiteral("S22-02-export"));
  ASSERT_EQ(p->dirtyCount(), 1);
  p->setServerSwitching(true);
  EXPECT_EQ(saveState(p.get(), QStringLiteral("S22-status")), QStringLiteral("locked"));
  auto* live = find<QAbstractButton>(p.get(), QStringLiteral("S22-02-live"));
  EXPECT_FALSE(live->isEnabled());
  EXPECT_TRUE(live->toolTip().contains(QStringLiteral("서버 전환 중")));
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S22-01-rect"))->isEnabled());
  click(p.get(), QStringLiteral("S22-save"));
  EXPECT_EQ(saveState(p.get(), QStringLiteral("S22-status")), QStringLiteral("queued"));
  EXPECT_TRUE(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).isEmpty());
  p->setServerSwitching(false);
  ASSERT_TRUE(waitFor([&] { return saveState(p.get(), QStringLiteral("S22-status")) == QStringLiteral("saved"); }));
  ASSERT_EQ(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).size(), 1);
  EXPECT_EQ(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).front().json()["privacy_masks"]["scopes"]["export"], false);
  EXPECT_TRUE(live->isEnabled());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S22-01-rect"))->isEnabled());
}

// [역할 · 권한] 링크 · 설정 메뉴 — 역할 페이지가 없으면 비활성 + 툴팁 · 녹음 잠김 칩은 자물쇠 아이콘
TEST_F(Handlers, S22LinksDisabledWhenScreenMissingAndAudioLockGlyph) {
  auto p = privacy([](const QString& intent, const QVariantMap&) { return intent != QLatin1String("settings.open"); });
  auto* roles = find<QPushButton>(p.get(), QStringLiteral("S22-03-roles"));
  EXPECT_FALSE(roles->isEnabled());
  EXPECT_TRUE(roles->toolTip().contains(QStringLiteral("roles")));
  EXPECT_FALSE(find<QAbstractButton>(p.get(), QStringLiteral("S22-nav-roles"))->isEnabled());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S22-nav-diag"))->isEnabled());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S22-nav-sec"))->isEnabled());  // 같은 카메라 설정 묶음
  auto* lock = find<QLabel>(p.get(), QStringLiteral("S22-05-lock"));
  EXPECT_EQ(lock->text(), QStringLiteral("잠김"));
  EXPECT_TRUE(lock->property("glyph").toBool());
}

// t.pick · m.pick · r.pick · delMask · revert
TEST_F(Handlers, S22ToolsSelectDeleteAndRevert) {
  auto p = privacy();
  click(p.get(), QStringLiteral("S22-01-rect"));
  EXPECT_EQ(p->canvas()->tool(), MaskCanvas::Tool::Rect);
  click(p.get(), QStringLiteral("S22-01-poly"));
  EXPECT_EQ(p->canvas()->tool(), MaskCanvas::Tool::Polygon);
  click(p.get(), QStringLiteral("S22-01-select"));
  EXPECT_EQ(p->canvas()->tool(), MaskCanvas::Tool::Select);
  // m.pick: 영상 위 마스크 2 를 누른다
  MaskCanvas* c = p->canvas();
  QTest::mouseClick(c, Qt::LeftButton, {}, QPoint(int(c->width() * 0.9), int(c->height() * 0.45)));
  EXPECT_EQ(c->selected(), QStringLiteral("m2"));
  auto* list = find<QListWidget>(p.get(), QStringLiteral("S22-01-list"));
  EXPECT_EQ(list->currentItem()->data(Qt::UserRole).toString(), QStringLiteral("m2"));
  // r.pick: 목록에서 마스크 1
  list->setCurrentRow(0);
  EXPECT_EQ(c->selected(), QStringLiteral("m1"));
  // delMask
  click(p.get(), QStringLiteral("S22-01-delete"));
  ASSERT_EQ(p->draft().masks.size(), 1u);
  EXPECT_EQ(p->draft().masks[0].id, QStringLiteral("m2"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S22-01-count")), QStringLiteral("1"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S22-status")), QStringLiteral("● 저장 안 됨 · 1"));
  click(p.get(), QStringLiteral("S22-revert"));
  EXPECT_EQ(p->draft().masks.size(), 2u);
  EXPECT_EQ(saveState(p.get(), QStringLiteral("S22-status")), QStringLiteral("saved"));
}

// sc.toggle(라이브 · 재생 · 내보내기) · 내보내기 경고 칩
TEST_F(Handlers, S22ScopeSwitches) {
  auto p = privacy();
  EXPECT_TRUE(find(p.get(), QStringLiteral("S22-02-export-warn"))->isVisible());
  click(p.get(), QStringLiteral("S22-02-export"));
  EXPECT_FALSE(p->draft().exporting);
  EXPECT_FALSE(find(p.get(), QStringLiteral("S22-02-export-warn"))->isVisible());
  click(p.get(), QStringLiteral("S22-02-live"));
  click(p.get(), QStringLiteral("S22-02-playback"));
  EXPECT_FALSE(p->draft().live);
  EXPECT_FALSE(p->draft().playback);
  EXPECT_EQ(p->dirtyCount(), 3);
}

// openBurn · closeDlg · confirmBurn · cancelBurn
TEST_F(Handlers, S22BurnInDialogFlow) {
  auto p = privacy();
  click(p.get(), QStringLiteral("S22-02-burn"));
  auto* dlg = p->findChild<ui::kit::DangerConfirm*>(QStringLiteral("S22-02-burn-confirm"));
  ASSERT_NE(dlg, nullptr);
  QTest::mouseClick(dlg->cancelButton(), Qt::LeftButton);  // closeDlg
  EXPECT_FALSE(p->draft().burn_in);
  dlg = p->askBurnIn();
  dlg->reasonEdit()->setText(QStringLiteral("민원"));
  dlg->nameEdit()->setText(QStringLiteral("정문 PTZ-01"));
  QTest::mouseClick(dlg->executeButton(), Qt::LeftButton);  // confirmBurn
  EXPECT_TRUE(p->draft().burn_in);
  EXPECT_TRUE(find(p.get(), QStringLiteral("S22-02-burn-on"))->isVisible());
  EXPECT_FALSE(find(p.get(), QStringLiteral("S22-02-burn"))->isVisible());
  click(p.get(), QStringLiteral("S22-02-burn-cancel"));  // cancelBurn
  EXPECT_FALSE(p->draft().burn_in);
  EXPECT_TRUE(find(p.get(), QStringLiteral("S22-02-burn"))->isVisible());
}

// toggleLiveUnmask · confirmRes · save — 저장 본문에 live_unmask · resolution_review:null
TEST_F(Handlers, S22LiveUnmaskAndResolutionConfirmSave) {
  auto p = privacy();
  ASSERT_TRUE(waitFor([&] { return text(p.get(), QStringLiteral("S22-03-recent")).endsWith(QStringLiteral("lee.security")); }));
  auto* band = find(p.get(), QStringLiteral("S22-06"));
  EXPECT_TRUE(band->isVisible());
  EXPECT_EQ(text(p.get(), QStringLiteral("S22-06-text")), QStringLiteral("2560×1440 → 1920×1080"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S22-01-resolution")), QStringLiteral("1920×1080"));
  click(p.get(), QStringLiteral("S22-06-confirm"));
  EXPECT_FALSE(band->isVisible());
  EXPECT_TRUE(text(p.get(), QStringLiteral("S22-01-resolution")).endsWith(QStringLiteral("· 확인됨")));
  click(p.get(), QStringLiteral("S22-03-live"));
  EXPECT_EQ(text(p.get(), QStringLiteral("S22-03-live-label")), QStringLiteral("허용"));
  EXPECT_EQ(p->dirtyCount(), 2);
  click(p.get(), QStringLiteral("S22-save"));
  ASSERT_TRUE(waitFor([&] { return saveState(p.get(), QStringLiteral("S22-status")) == QStringLiteral("saved"); }));
  const json body = http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).front().json();
  EXPECT_EQ(body["privacy_masks"]["live_unmask"], true);
  EXPECT_TRUE(body["privacy_masks"]["resolution_review"].is_null());
  EXPECT_FALSE(band->isVisible());
}

// 설정 메뉴: 카메라 묶음은 같은 카메라로 카메라 설정을, 시스템은 그 페이지를 연다 · 허용 프리셋 칩
TEST_F(Handlers, S22NavAndPresetChips) {
  auto p = privacy();
  QSignalSpy cam(p.get(), &PrivacyPage::cameraSettingsRequested);
  QSignalSpy intents(p.get(), &PrivacyPage::intentRequested);
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S22-nav-privacy"))->property("current").toBool());
  click(p.get(), QStringLiteral("S22-nav-sec"));
  ASSERT_EQ(cam.size(), 1);
  EXPECT_EQ(cam.front()[0].toString(), QStringLiteral("a"));
  EXPECT_EQ(cam.front()[1].toString(), QStringLiteral("sec"));
  click(p.get(), QStringLiteral("S22-nav-roles"));
  ASSERT_EQ(intents.size(), 1);
  EXPECT_EQ(intents.front()[1].toMap().value(QStringLiteral("page")).toString(), QStringLiteral("roles"));
  // 칩: 끄면 허용 목록이 그것만 빠진다
  click(p.get(), QStringLiteral("S22-04-preset-2"));
  EXPECT_TRUE(p->ptz().restrict_presets);
  EXPECT_EQ(p->ptz().presets, QStringList{QStringLiteral("1")});
  click(p.get(), QStringLiteral("S22-04-preset-2"));
  EXPECT_FALSE(p->ptz().restrict_presets);
  EXPECT_EQ(p->dirtyCount(), 0);
}
