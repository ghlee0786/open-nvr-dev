// 카메라 설정(S10) · 프라이버시(S22) 화면 시험 — 가짜 REST 로 목록 · 상세 채움 · 바뀐 항목 표시 · 저장 본문 · 저장 실패 띠(다시 시도)
// · 녹화 끄기 위험 확인 · 스케줄 칠하기 · 그룹에 적용 · 권한 없음 · 장치 교체 서버 준비 중 · 마스크 그리기 · 서버 준비 중 판정 · 설치를 본다.
#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/camera_settings/camera_settings_page.h"
#include "screens/camera_settings/mask_canvas.h"
#include "screens/camera_settings/privacy_page.h"
#include "screens/camera_settings/schedule_grid.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::camera_settings;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

json profile(const char* token, int w, int h, double fps, int kbps, int gov) {
  return {{"token", token}, {"codec", "H.264"}, {"width", w}, {"height", h}, {"fps", fps}, {"bitrate_kbps", kbps}, {"gov", gov}};
}

json camera(const char* id, const char* name) {
  return {{"id", id},
          {"name", name},
          {"host", "10.0.0.21"},
          {"http_port", 80},
          {"username", "admin"},
          {"model", "XNP-6400"},
          {"rtsp_transport", "tcp"},
          {"record_profile", "profile1"},
          {"live_profile", "profile3"},
          {"media_profiles", {profile("profile1", 2560, 1440, 20, 4096, 20), profile("profile3", 640, 360, 15, 768, 15)}},
          {"groups", {"g1"}},
          {"capabilities", {{"ptz", {{"supported", true}, {"presets", {{{"token", "1"}, {"name", "정문 전경"}}}}}}}},
          {"recording",
           {{"mode", "continuous"},
            {"schedule", nullptr},
            {"segment_seconds", 4},
            {"pre_event_s", 5},
            {"post_event_s", 10},
            {"retention_days", 30},
            {"record_audio", false},
            {"cipher_suite", "ARIA256-GCM"},
            {"dual_record", false},
            {"event_storage", ""}}}};
}

class CameraSettingsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    cams_["a"] = camera("a", "정문 PTZ-01");
    cams_["b"] = camera("b", "로비");
    http_.route("GET", "/api/v1/cameras", [this](const auto&) {
      return Response::json(200, json::array({cams_["a"], cams_["b"]}));
    });
    for (const char* id : {"a", "b"}) {
      const std::string sid = id;
      http_.route("GET", QStringLiteral("/api/v1/cameras/%1").arg(id), [this, sid](const auto&) { return Response::json(200, cams_[sid]); });
      http_.route("PUT", QStringLiteral("/api/v1/cameras/%1").arg(id), [this, sid](const FakeHttpServer::Request& req) {
        if (put_status_ != 200) return Response::error(put_status_, QStringLiteral("internal"), QStringLiteral("디스크 오류"));
        json patch = req.json();
        patch.erase("reason");
        cams_[sid].update(patch);
        cams_[sid].erase("password");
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
    http_.route("GET", "/api/v1/cameras/a/diagnostics", [](const auto&) {
      return Response::json(200, {{"channels", {{"record", {{"state", "streaming"}, {"stats", {{"bitrate_kbps", 4000.0}}}}}}}});
    });
    rest_.setBaseUrl(http_.url());
  }

  std::unique_ptr<CameraSettingsPage> page() {
    auto p = std::make_unique<CameraSettingsPage>(CameraSettingsPage::Deps{&rest_, nullptr});
    p->resize(1200, 900);
    p->show();
    auto* state = p->findChild<ui::kit::ScreenState*>(QStringLiteral("S10-state"));
    EXPECT_TRUE(waitFor([&] { return state->state() == SState::Ready && p->base().contains("id"); }));
    return p;
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static QString status(QWidget* root) { return find<QLabel>(root, QStringLiteral("S10-status"))->property("saveState").toString(); }

  FakeHttpServer http_;
  net::RestClient rest_;
  std::map<std::string, json> cams_;
  int put_status_ = 200;
};

}  // namespace

TEST_F(CameraSettingsTest, LoadsCameraIntoFields) {
  auto p = page();
  EXPECT_EQ(p->objectName(), QStringLiteral("S10"));
  EXPECT_EQ(p->camera(), QStringLiteral("a"));
  EXPECT_EQ(find<QComboBox>(p.get(), QStringLiteral("S10-camera"))->count(), 2);
  EXPECT_EQ(find<QLineEdit>(p.get(), QStringLiteral("S10-name"))->text(), QStringLiteral("정문 PTZ-01"));
  EXPECT_EQ(find<QComboBox>(p.get(), QStringLiteral("S10-camera"))->currentText(), QStringLiteral("정문 PTZ-01"));
  EXPECT_TRUE(find<QComboBox>(p.get(), QStringLiteral("S10-02-record"))->currentText().startsWith(QStringLiteral("profile1 · H.264 2560×1440")));
  EXPECT_EQ(find<QComboBox>(p.get(), QStringLiteral("S10-02-live"))->currentData().toString(), QStringLiteral("profile3"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-03-small"))->text(), QStringLiteral("라이브 · 640×360"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-05-value"))->text(), QStringLiteral("4초"));
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-05-p4"))->isChecked());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-04-continuous"))->isChecked());
  EXPECT_FALSE(find<ScheduleGrid>(p.get(), QStringLiteral("S10-04-grid"))->editable());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-06-audio-lock"))->text(), QStringLiteral("잠김"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S10-06-audio"))->isEnabled());  // 서버 준비 중
  EXPECT_EQ(status(p.get()), QStringLiteral("saved"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S10-save"))->isEnabled());
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S10-failed"))->isVisible());
  // 실측 비트레이트 · 녹화 채널 상태 · 그룹
  ASSERT_TRUE(waitFor([&] { return find<QLabel>(p.get(), QStringLiteral("S10-09-node"))->text().startsWith(QStringLiteral("43.2 GB")); }));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-head-rec"))->text(), QStringLiteral("● REC · 녹화 채널 수신 중"));
  ASSERT_TRUE(waitFor([&] { return find<QLabel>(p.get(), QStringLiteral("S10-05-groupname"))->text() == QStringLiteral("Group1 · 2대"); }));
}

TEST_F(CameraSettingsTest, EditMarksDirtyAndSaveSendsOnePatch) {
  auto p = page();
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S10-05-up")), Qt::LeftButton);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-05-value"))->text(), QStringLiteral("5초"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S10-05-changed"))->isVisible());
  EXPECT_FALSE(find<QLabel>(p.get(), QStringLiteral("S10-02-changed"))->isVisible());
  EXPECT_EQ(status(p.get()), QStringLiteral("dirty"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-status"))->text(), QStringLiteral("● 저장 안 됨 · 1"));
  EXPECT_FALSE(find<QComboBox>(p.get(), QStringLiteral("S10-camera"))->isEnabled());  // 저장 · 되돌리기 전에는 못 바꿈

  auto* name = find<QLineEdit>(p.get(), QStringLiteral("S10-name"));
  // keyClicks 는 글자를 Latin-1 로 보내므로 한글 대신 영문으로 친다
  name->selectAll();
  QTest::keyClicks(name, QStringLiteral("Gate PTZ-02"));
  EXPECT_EQ(p->dirtyCount(), 2);

  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S10-save")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return status(p.get()) == QStringLiteral("saved"); }));
  const auto puts = http_.requests("PUT", QStringLiteral("/api/v1/cameras/a"));
  ASSERT_EQ(puts.size(), 1);
  const json body = puts.front().json();
  EXPECT_EQ(body["name"], "Gate PTZ-02");
  EXPECT_EQ(body["recording"]["segment_seconds"], 5);
  EXPECT_EQ(body["recording"]["retention_days"], 30);  // 녹화 설정은 통째로
  EXPECT_FALSE(body.contains("host"));
  EXPECT_EQ(p->dirtyCount(), 0);
  EXPECT_TRUE(find<QComboBox>(p.get(), QStringLiteral("S10-camera"))->isEnabled());
  EXPECT_FALSE(find<QLabel>(p.get(), QStringLiteral("S10-05-changed"))->isVisible());
}

TEST_F(CameraSettingsTest, SaveFailureKeepsChangesUntilRetry) {
  auto p = page();
  QTest::mouseClick(find<QAbstractButton>(p.get(), QStringLiteral("S10-05-p10")), Qt::LeftButton);
  put_status_ = 500;
  p->save();
  ASSERT_TRUE(waitFor([&] { return p->saveFailed(); }));
  EXPECT_EQ(status(p.get()), QStringLiteral("failed"));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S10-failed"))->isVisible());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-failed-text"))->text(), QStringLiteral("디스크 오류 · 변경 1개 유지"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-05-value"))->text(), QStringLiteral("10초"));  // 화면 값은 그대로

  put_status_ = 200;
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S10-retry")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return status(p.get()) == QStringLiteral("saved"); }));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S10-failed"))->isVisible());
  EXPECT_EQ(cams_["a"]["recording"]["segment_seconds"], 10);

  // [버리기] = 되돌리기
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S10-05-down")), Qt::LeftButton);
  put_status_ = 500;
  p->save();
  ASSERT_TRUE(waitFor([&] { return p->saveFailed(); }));
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S10-discard")), Qt::LeftButton);
  EXPECT_EQ(p->dirtyCount(), 0);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-05-value"))->text(), QStringLiteral("10초"));
}

TEST_F(CameraSettingsTest, RecordingOffNeedsDangerConfirm) {
  auto p = page();
  QTest::mouseClick(find<QAbstractButton>(p.get(), QStringLiteral("S10-04-off")), Qt::LeftButton);
  auto* dlg = p->findChild<ui::kit::DangerConfirm*>(QStringLiteral("S10-04-off"));
  ASSERT_NE(dlg, nullptr);
  // 확인 전에는 초안도 그대로 · 버튼 표시는 지금 모드
  EXPECT_EQ(p->draft()["recording"]["mode"], "continuous");
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-04-continuous"))->isChecked());
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->reasonEdit()->setText(QStringLiteral("정문 공사"));
  dlg->nameEdit()->setText(QStringLiteral("정문 PTZ-01"));
  ASSERT_TRUE(dlg->executeButton()->isEnabled());
  QTest::mouseClick(dlg->executeButton(), Qt::LeftButton);
  EXPECT_EQ(p->draft()["recording"]["mode"], "off");
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S10-04-off"))->isChecked());
  EXPECT_EQ(cams_["a"]["recording"]["mode"], "continuous");  // 저장 전에는 서버에 안 감
  // 와이어프레임 confirmOff: 머리 REC 글은 확인 즉시(저장 전) 초안 mode 로 바뀐다
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-head-rec"))->text(), QStringLiteral("○ 녹화 꺼짐"));
  p->save();
  ASSERT_TRUE(waitFor([&] { return status(p.get()) == QStringLiteral("saved"); }));
  const json body = http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).front().json();
  EXPECT_EQ(body["recording"]["mode"], "off");
  EXPECT_EQ(body["reason"], "정문 공사");
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-head-rec"))->text(), QStringLiteral("○ 녹화 꺼짐"));

  // 취소하면 아무것도 바뀌지 않는다
  QTest::mouseClick(find<QAbstractButton>(p.get(), QStringLiteral("S10-04-event")), Qt::LeftButton);
  EXPECT_EQ(p->draft()["recording"]["mode"], "event");
}

TEST_F(CameraSettingsTest, SchedulePaintsOnlyInScheduleMode) {
  auto p = page();
  auto* grid = find<ScheduleGrid>(p.get(), QStringLiteral("S10-04-grid"));
  QTest::mouseClick(grid, Qt::LeftButton, {}, grid->cellCenter(0, 3));
  EXPECT_EQ(p->dirtyCount(), 0);  // 연속 모드에서는 칠하지 않는다
  QTest::mouseClick(find<QAbstractButton>(p.get(), QStringLiteral("S10-04-schedule")), Qt::LeftButton);
  ASSERT_TRUE(grid->editable());
  QTest::mouseClick(find<QAbstractButton>(p.get(), QStringLiteral("S10-04-brush-n")), Qt::LeftButton);
  QTest::mouseClick(grid, Qt::LeftButton, {}, grid->cellCenter(0, 3));
  QTest::mouseClick(find<QAbstractButton>(p.get(), QStringLiteral("S10-04-brush-e")), Qt::LeftButton);
  QTest::mouseClick(grid, Qt::LeftButton, {}, grid->cellCenter(6, 23));
  const Schedule s = scheduleFromJson(p->draft()["recording"]["schedule"]);
  EXPECT_EQ(s.at(0, 3), kNone);
  EXPECT_EQ(s.at(6, 23), kEvent);
  EXPECT_EQ(s.at(0, 4), kContinuous);
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S10-04-changed"))->isVisible());
  EXPECT_FALSE(find<QLabel>(p.get(), QStringLiteral("S10-04-note"))->isVisible());
  p->revert();
  EXPECT_FALSE(grid->editable());
  EXPECT_EQ(p->dirtyCount(), 0);
}

TEST_F(CameraSettingsTest, GroupApplySendsSegmentToOtherMembersOnSave) {
  auto p = page();
  ASSERT_TRUE(waitFor([&] { return find<QPushButton>(p.get(), QStringLiteral("S10-05-group"))->isEnabled(); }));
  QTest::mouseClick(find<QAbstractButton>(p.get(), QStringLiteral("S10-05-p6")), Qt::LeftButton);
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S10-05-group")), Qt::LeftButton);
  auto* dlg = p->findChild<QDialog*>(QStringLiteral("S10-05-dialog"));
  ASSERT_NE(dlg, nullptr);
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S10-05-dialog-apply")), Qt::LeftButton);
  EXPECT_TRUE(p->groupPending());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S10-05-group-pending"))->text(), QStringLiteral("● 2대에 적용 예정"));
  EXPECT_EQ(p->dirtyCount(), 2);
  p->save();
  ASSERT_TRUE(waitFor([&] { return !p->groupPending() && status(p.get()) == QStringLiteral("saved"); }));
  const auto rec = http_.requests("PUT", QStringLiteral("/api/v1/cameras/b/recording"));
  ASSERT_EQ(rec.size(), 1);
  EXPECT_EQ(rec.front().json(), json({{"segment_seconds", 6}}));
  EXPECT_EQ(cams_["a"]["recording"]["segment_seconds"], 6);
}

TEST_F(CameraSettingsTest, ForbiddenSaveTurnsReadOnly) {
  auto p = page();
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S10-05-up")), Qt::LeftButton);
  put_status_ = 403;
  p->save();
  ASSERT_TRUE(waitFor([&] { return p->saveFailed(); }));
  EXPECT_TRUE(p->readOnly());
  EXPECT_EQ(status(p.get()), QStringLiteral("readonly"));
  EXPECT_FALSE(find<QLineEdit>(p.get(), QStringLiteral("S10-name"))->isEnabled());
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S10-save"))->isEnabled());
}

TEST_F(CameraSettingsTest, ReplaceShowsServerPendingFromRealCall) {
  auto p = page();
  QDialog* dlg = p->askReplace();
  ASSERT_NE(dlg, nullptr);
  EXPECT_EQ(find<QLineEdit>(dlg, QStringLiteral("S10-10-host"))->text(), QStringLiteral("10.0.0.21"));
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S10-10-start")), Qt::LeftButton);
  auto* result = find<QLabel>(dlg, QStringLiteral("S10-10-result"));
  ASSERT_TRUE(waitFor([&] { return result->isVisible(); }));
  EXPECT_EQ(result->property("screenState").toString(), QStringLiteral("server_pending"));
  EXPECT_EQ(http_.requests("POST", QStringLiteral("/api/v1/cameras/a/replace")).size(), 1);
  dlg->reject();
}

TEST_F(CameraSettingsTest, EmptyCameraListShowsAddAction) {
  http_.route("GET", "/api/v1/cameras", [](const auto&) { return Response::json(200, json::array()); });
  CameraSettingsPage p({&rest_, nullptr});
  QSignalSpy intents(&p, &CameraSettingsPage::intentRequested);
  p.show();
  auto* state = find<ui::kit::ScreenState>(&p, QStringLiteral("S10-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::Empty; }));
  emit state->actionRequested();
  ASSERT_EQ(intents.size(), 1);
  EXPECT_EQ(intents.front().front().toString(), QStringLiteral("camera.add"));
}

// ---------------------------------------------------------------- S22

TEST_F(CameraSettingsTest, PrivacyDrawsMasksButSaveWaitsForServer) {
  PrivacyPage p({&rest_, nullptr, nullptr});
  p.resize(1440, 860);
  p.show();
  auto* state = find<ui::kit::ScreenState>(&p, QStringLiteral("S22-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::Ready; }));
  EXPECT_EQ(p.objectName(), QStringLiteral("S22"));
  // 카메라 JSON 에 privacy_masks · ptz_limits 가 없다 → 서버 준비 중
  EXPECT_TRUE(p.serverPending());
  auto* pending = find<QWidget>(&p, QStringLiteral("S22-pending"));
  EXPECT_TRUE(pending->isVisible());
  EXPECT_EQ(pending->property("screenState").toString(), QStringLiteral("server_pending"));
  EXPECT_EQ(find<QLabel>(&p, QStringLiteral("S22-03-live-label"))->text(), QStringLiteral("허용 안 함"));
  EXPECT_EQ(find<ui::kit::ScreenState>(&p, QStringLiteral("S22-04-state"))->state(), SState::Ready);
  EXPECT_NE(p.findChild<QAbstractButton*>(QStringLiteral("S22-04-preset-1")), nullptr);  // 조사 결과의 프리셋
  EXPECT_EQ(find<QLabel>(&p, QStringLiteral("S22-01-resolution"))->text(), QStringLiteral("2560×1440 · 녹화 채널"));

  // 사각형: 끌어 그리기 · 누르기만 = 기본 크기
  MaskCanvas* canvas = p.canvas();
  QTest::mouseClick(find<QAbstractButton>(&p, QStringLiteral("S22-01-rect")), Qt::LeftButton);
  const QSize sz = canvas->size();
  QTest::mousePress(canvas, Qt::LeftButton, {}, QPoint(sz.width() / 10, sz.height() / 10));
  QMouseEvent move(QEvent::MouseMove, QPointF(sz.width() * 0.3, sz.height() * 0.4), canvas->mapToGlobal(QPointF(sz.width() * 0.3, sz.height() * 0.4)),
                   Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(canvas, &move);
  QTest::mouseRelease(canvas, Qt::LeftButton, {}, QPoint(sz.width() * 3 / 10, sz.height() * 4 / 10));
  ASSERT_EQ(p.draft().masks.size(), 1u);
  EXPECT_EQ(p.draft().masks[0].name, QStringLiteral("마스크 1"));
  EXPECT_NEAR(p.draft().masks[0].points[2].x(), 0.3, 0.01);
  QTest::mouseClick(canvas, Qt::LeftButton, {}, QPoint(sz.width() / 2, sz.height() / 2));
  ASSERT_EQ(p.draft().masks.size(), 2u);
  EXPECT_NEAR(p.draft().masks[1].points[0].x(), 0.5 - MaskCanvas::kDefaultRect / 2, 0.01);

  // 다각형: 세 점 + 첫 점 다시 누르기
  QTest::mouseClick(find<QAbstractButton>(&p, QStringLiteral("S22-01-poly")), Qt::LeftButton);
  const QPoint a(sz.width() * 7 / 10, sz.height() / 10), b(sz.width() * 9 / 10, sz.height() / 10), c(sz.width() * 8 / 10, sz.height() * 3 / 10);
  for (QPoint pt : {a, b, c}) QTest::mouseClick(canvas, Qt::LeftButton, {}, pt);
  EXPECT_EQ(canvas->pendingPoints(), 3);
  QTest::mouseClick(canvas, Qt::LeftButton, {}, a);
  ASSERT_EQ(p.draft().masks.size(), 3u);
  EXPECT_EQ(p.draft().masks[2].kind, Mask::Kind::Polygon);
  EXPECT_EQ(find<QListWidget>(&p, QStringLiteral("S22-01-list"))->count(), 3);
  EXPECT_EQ(find<QLabel>(&p, QStringLiteral("S22-01-count"))->text(), QStringLiteral("3"));

  // Del = 고른 것(방금 그린 다각형) 지우기 · 저장은 서버 준비 중이라 잠김
  QTest::keyClick(canvas, Qt::Key_Delete);
  EXPECT_EQ(p.draft().masks.size(), 2u);
  EXPECT_EQ(p.dirtyCount(), 1);
  EXPECT_EQ(find<QLabel>(&p, QStringLiteral("S22-status"))->property("saveState").toString(), QStringLiteral("dirty"));
  EXPECT_FALSE(find<QPushButton>(&p, QStringLiteral("S22-save"))->isEnabled());
  p.save();
  EXPECT_TRUE(http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).isEmpty());
  p.revert();
  EXPECT_TRUE(p.draft().masks.empty());
}

TEST_F(CameraSettingsTest, PrivacyBurnInConfirmAndSaveWhenServerSupportsIt) {
  cams_["a"]["privacy_masks"] = privacyToJson({});
  cams_["a"]["ptz_limits"] = ptzToJson({});
  PrivacyPage p({&rest_, nullptr, nullptr});
  p.resize(1440, 860);
  p.show();
  ASSERT_TRUE(waitFor([&] { return find<ui::kit::ScreenState>(&p, QStringLiteral("S22-state"))->state() == SState::Ready; }));
  EXPECT_FALSE(p.serverPending());
  EXPECT_FALSE(find<QWidget>(&p, QStringLiteral("S22-pending"))->isVisible());

  QTest::mouseClick(find<QAbstractButton>(&p, QStringLiteral("S22-01-rect")), Qt::LeftButton);
  QTest::mouseClick(p.canvas(), Qt::LeftButton, {}, p.canvas()->rect().center());
  find<QAbstractButton>(&p, QStringLiteral("S22-02-export"))->setChecked(true);
  EXPECT_TRUE(find<QLabel>(&p, QStringLiteral("S22-02-export-warn"))->isVisible());
  find<QSpinBox>(&p, QStringLiteral("S22-04-pan-min"))->setValue(-60);
  find<QAbstractButton>(&p, QStringLiteral("S22-04-preset-1"))->setChecked(false);

  ui::kit::DangerConfirm* dlg = p.askBurnIn();
  ASSERT_NE(dlg, nullptr);
  dlg->reasonEdit()->setText(QStringLiteral("인접 주택 민원"));
  dlg->nameEdit()->setText(QStringLiteral("정문 PTZ-01"));
  QTest::mouseClick(dlg->executeButton(), Qt::LeftButton);
  EXPECT_TRUE(p.draft().burn_in);
  EXPECT_TRUE(find<QWidget>(&p, QStringLiteral("S22-02-burn-on"))->isVisible());

  ASSERT_TRUE(find<QPushButton>(&p, QStringLiteral("S22-save"))->isEnabled());
  QTest::mouseClick(find<QPushButton>(&p, QStringLiteral("S22-save")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return find<QLabel>(&p, QStringLiteral("S22-status"))->property("saveState") == QStringLiteral("saved"); }));
  const json body = http_.requests("PUT", QStringLiteral("/api/v1/cameras/a")).front().json();
  EXPECT_EQ(body["privacy_masks"]["masks"].size(), 1u);
  EXPECT_EQ(body["privacy_masks"]["scopes"]["export"], true);
  EXPECT_EQ(body["privacy_masks"]["burn_in"], true);
  EXPECT_EQ(body["ptz_limits"]["pan"][0], -60);
  EXPECT_EQ(body["ptz_limits"]["presets"], json::array());  // 하나뿐인 프리셋을 끄면 빈 허용 목록(= 프리셋 이동 금지)
  EXPECT_EQ(body["reason"], "인접 주택 민원");
  EXPECT_EQ(p.dirtyCount(), 0);
}

TEST(CameraSettingsInstall, RegistersSettingsPages) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installCameraSettings(ctx);
  EXPECT_TRUE(window.settingsPageIds().contains(QStringLiteral("camera")));
  EXPECT_TRUE(window.settingsPageIds().contains(QStringLiteral("privacy")));
  EXPECT_EQ(window.settingsPage(QStringLiteral("camera")), nullptr);  // 처음 열 때 만든다
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("camera")}});
  QWidget* page = window.settingsPage(QStringLiteral("camera"));
  ASSERT_NE(page, nullptr);
  EXPECT_EQ(page->objectName(), QStringLiteral("S10"));
  // 로그인 전(권한 없음) = 읽기 전용
  EXPECT_TRUE(qobject_cast<CameraSettingsPage*>(page)->readOnly());
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("privacy")}});
  ASSERT_NE(window.settingsPage(QStringLiteral("privacy")), nullptr);
  EXPECT_EQ(window.settingsPage(QStringLiteral("privacy"))->objectName(), QStringLiteral("S22"));
}
