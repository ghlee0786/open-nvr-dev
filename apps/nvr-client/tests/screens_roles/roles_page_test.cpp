// 사용자 · 권한(S12) 화면 시험 — 가짜 REST 로 목록 · 권한 맵 채움 · 칸 바꾸기 · 실효 권한 미리보기 · 저장 확인(권한 축소 = 위험 확인)
// · 저장 본문 · 저장 실패 띠 · 잠금 정책 서버 준비 중 · 잠금 해제 · 비밀번호 초기화 · 감사자 프로파일 · 서버 준비 중 · 권한 없음 · 설치를 본다.
#include <QCheckBox>
#include <QDateTime>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/roles/roles_page.h"
#include "screens/roles/roles_widgets.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::roles;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

class RolesPageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    roles_["op"] = {{"id", "op"},
                    {"name", "정문 관제요원"},
                    {"builtin", false},
                    {"global", {"camera.discover"}},
                    {"camera_rules", {{{"scope", "all"}, {"target", ""}, {"allow", 1}, {"deny", 0}}}},
                    {"playback_limit_hours", 72},
                    {"ptz_priority", 50},
                    {"session_limit", 1},
                    {"allowed_ips", json::array()}};
    roles_["aud"] = {{"id", "aud"}, {"name", "감사자"}, {"builtin", true}, {"global", {"audit.view"}}, {"camera_rules", json::array()}};
    users_ = json::array({{{"id", "u1"}, {"username", "park.op"}, {"display_name", "박관제"}, {"roles", {"op"}}, {"enabled", true}},
                          {{"id", "u2"}, {"username", "jung.audit"}, {"display_name", "정감사"}, {"roles", {"aud"}}, {"enabled", true}}});
    http_.route("GET", "/api/v1/roles", [this](const auto&) {
      if (roles_status_ != 200) return Response::error(roles_status_, QStringLiteral("x"), QStringLiteral("x"));
      return Response::json(200, json::array({roles_["aud"], roles_["op"]}));  // 서버처럼 감사자가 먼저 — 처음 고르는 것은 op
    });
    http_.route("PUT", "/api/v1/roles/op", [this](const FakeHttpServer::Request& req) {
      if (put_status_ != 200) return Response::error(put_status_, QStringLiteral("conflict"), QStringLiteral("충돌"));
      json patch = req.json();
      patch.erase("reason");
      patch.erase("lock_mode");  // 이 서버는 잠금 정책을 모른다(조용히 버림)
      patch.erase("idle_lock_minutes");
      patch.erase("work_hours");
      roles_["op"].update(patch);
      return Response::json(200, roles_["op"]);
    });
    http_.route("GET", "/api/v1/users", [this](const auto&) { return Response::json(200, users_); });
    // PRD R8.6 전체 보안 정책(system.config) — 잠금 방식 · 유휴 잠금은 프로파일이 아니라 여기서 정한다(spare 12)
    http_.route("GET", "/api/v1/system/security-policy", [this](const auto&) {
      if (policy_status_ != 200) return Response::error(policy_status_, QStringLiteral("forbidden"), QStringLiteral("권한 없음"));
      return Response::json(200, {{"mgmt_idle_s", 600}, {"work_idle_s", 300}, {"lock_mode", "operation"}, {"absolute_s", 43200}});
    });
    http_.route("POST", "/api/v1/users/u1/password-reset", [](const auto&) { return Response::json(200, {{"ok", true}}); });
    http_.route("GET", "/api/v1/regions", [](const auto&) {
      return Response::json(200, json::array({{{"id", "r1"}, {"parent_id", ""}, {"name", "본관동"}}}));
    });
    http_.route("GET", "/api/v1/groups", [](const auto&) {
      return Response::json(200, json::array({{{"id", "g1"}, {"name", "정문 감시"}, {"members", {"a"}}}}));
    });
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "a"}, {"name", "정문 PTZ-01"}, {"region_id", "r1"}},
                                              {{"id", "b"}, {"name", "로비"}, {"region_id", ""}}}));
    });
    rest_.setBaseUrl(http_.url());
  }

  // 행: 0 전체 · 1 본관동 · 2 정문 PTZ-01 · 3 로비 · 4 그룹 · 정문 감시
  std::unique_ptr<RolesPage> page() {
    auto p = std::make_unique<RolesPage>(RolesPage::Deps{&rest_, nullptr});
    p->resize(1440, 900);
    p->show();
    auto* state = p->findChild<ui::kit::ScreenState*>(QStringLiteral("S12-state"));
    EXPECT_TRUE(waitFor([&] { return state->state() == SState::Ready && !p->role().isEmpty(); }));
    return p;
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static PermCell* cell(QWidget* root, int row, int bit) {
    return find<PermCell>(root, QStringLiteral("S12-04-cell-%1-%2").arg(row).arg(bit));
  }
  static QString status(QWidget* root) { return find<QWidget>(root, QStringLiteral("S12-status"))->property("saveState").toString(); }
  static QString mark(QWidget* root, const QString& name) { return find<StatusMark>(root, name)->text(); }
  // S12-07 의 [적용] → 권한 축소면 위험 확인(2단계)
  static ui::kit::DangerConfirm* applyToDanger(RolesPage* p) {
    QDialog* dlg = p->askSave();
    EXPECT_NE(dlg, nullptr);
    if (!dlg) return nullptr;
    EXPECT_EQ(dlg->objectName(), QStringLiteral("S12-07"));
    QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S12-07-apply")), Qt::LeftButton);
    auto* danger = p->findChild<ui::kit::DangerConfirm*>(QStringLiteral("S12-07-danger"));
    EXPECT_NE(danger, nullptr);
    return danger;
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  std::map<std::string, json> roles_;
  json users_;
  int roles_status_ = 200;
  int put_status_ = 200;
  int policy_status_ = 200;  // GET /system/security-policy
};

}  // namespace

TEST_F(RolesPageTest, LoadsUsersProfilesAndMatrix) {
  auto p = page();
  EXPECT_EQ(p->objectName(), QStringLiteral("S12"));
  EXPECT_EQ(p->role(), QStringLiteral("op"));
  EXPECT_EQ(find<QListWidget>(p.get(), QStringLiteral("S12-01-list"))->count(), 2);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-01-count"))->text(), QStringLiteral("2"));
  EXPECT_EQ(find<QListWidget>(p.get(), QStringLiteral("S12-02-list"))->count(), 2);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-name"))->text(), QStringLiteral("정문 관제요원"));
  ASSERT_EQ(p->rows().size(), 5);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-04-row-2"))->text(), QStringLiteral("정문 PTZ-01"));
  EXPECT_EQ(cell(p.get(), 0, 0)->property("cell").toString(), QStringLiteral("allow"));
  EXPECT_EQ(cell(p.get(), 2, 0)->property("cell").toString(), QStringLiteral("inherit"));
  EXPECT_EQ(cell(p.get(), 2, 0)->text(), QStringLiteral("✓"));
  EXPECT_EQ(cell(p.get(), 2, 1)->property("cell").toString(), QStringLiteral("none"));
  EXPECT_TRUE(find<QCheckBox>(p.get(), QStringLiteral("S12-03-camera.discover"))->isChecked());
  EXPECT_EQ(p->findChild<QCheckBox*>(QStringLiteral("S12-03-audit.view")), nullptr);  // 감사자 전용
  // request.manage 는 서버 전역 권한 목록(nvrcore dto.h kGlobalAll)에 들어왔다 — 이제 아는 권한이라 고를 수 있다.
  auto* request = find<QCheckBox>(p.get(), QStringLiteral("S12-03-request.manage"));
  EXPECT_TRUE(request->property("known").toBool());
  EXPECT_TRUE(request->isEnabled());
  EXPECT_TRUE(request->toolTip().isEmpty());
  EXPECT_EQ(find<QComboBox>(p.get(), QStringLiteral("S12-05-range"))->currentData().toInt(), 72);
  EXPECT_EQ(status(p.get()), QStringLiteral("saved"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S12-save"))->isEnabled());
}

TEST_F(RolesPageTest, PreviewFollowsDraft) {
  auto p = page();
  // 카메라 2대 → 구획(목록 상자는 숨김). 처음 = 첫 카메라(행 2)
  EXPECT_FALSE(find<QComboBox>(p.get(), QStringLiteral("S12-06-camera"))->isVisible());
  EXPECT_EQ(p->previewCamera(), 2);
  EXPECT_EQ(find<QComboBox>(p.get(), QStringLiteral("S12-06-user"))->currentData().toString(), QStringLiteral("u1"));
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-06-mark-0")), QStringLiteral("허용"));
  EXPECT_EQ(find<StatusMark>(p.get(), QStringLiteral("S12-06-mark-0"))->sym(), StatusMark::Sym::Ok);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-06-src-0"))->text(), QStringLiteral("전체 카메라 상속"));
  // 그룹 거부 → 그룹 안의 카메라만 거부
  QTest::mouseClick(cell(p.get(), 4, 0), Qt::LeftButton);
  QTest::mouseClick(cell(p.get(), 4, 0), Qt::LeftButton);
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-06-mark-0")), QStringLiteral("거부"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-06-src-0"))->text(), QStringLiteral("그룹 · 정문 감시 상속 · 거부 우선 · 변경됨"));
  EXPECT_EQ(cell(p.get(), 2, 0)->property("cell").toString(), QStringLiteral("inherit"));
  EXPECT_EQ(cell(p.get(), 2, 0)->text(), QStringLiteral("✕"));
  EXPECT_TRUE(cell(p.get(), 4, 0)->property("changed").toBool());
  QTest::mouseClick(find<QAbstractButton>(p.get(), QStringLiteral("S12-06-cam-3")), Qt::LeftButton);  // 로비(그룹 밖)
  EXPECT_EQ(p->previewCamera(), 3);
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-06-mark-0")), QStringLiteral("허용"));
}

TEST_F(RolesPageTest, GrowingSaveUsesPlainConfirm) {
  auto p = page();
  QTest::mouseClick(cell(p.get(), 2, 2), Qt::LeftButton);  // 정문 PTZ-01 내보내기 허용
  EXPECT_EQ(status(p.get()), QStringLiteral("dirty"));
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-status")), QStringLiteral("저장 안 됨 · 1건"));
  p->selectRole(QStringLiteral("aud"));  // 바꾼 동안 다른 프로파일로 못 간다(목록은 흐리게 하지 않는다)
  EXPECT_EQ(p->role(), QStringLiteral("op"));
  EXPECT_EQ(find<QListWidget>(p.get(), QStringLiteral("S12-02-list"))->currentItem()->data(Qt::UserRole).toString(), QStringLiteral("op"));
  QDialog* dlg = p->askSave();
  ASSERT_NE(dlg, nullptr);
  EXPECT_EQ(dlg->objectName(), QStringLiteral("S12-07"));
  EXPECT_EQ(qobject_cast<ui::kit::DangerConfirm*>(dlg), nullptr);
  EXPECT_TRUE(find<QWidget>(dlg, QStringLiteral("S12-07-diff"))->property("text").toString().contains(QStringLiteral("정문 PTZ-01 · 내보내기 : 없음 → 허용")));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S12-07-cut"))->text(), QStringLiteral("끊기는 영상 세션 없음"));
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S12-07-apply")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return status(p.get()) == QStringLiteral("saved"); }));
  const json body = http_.requests("PUT", QStringLiteral("/api/v1/roles/op")).front().json();
  EXPECT_FALSE(body.contains("reason"));
  EXPECT_FALSE(body.contains("lock_mode"));  // 서버가 모르는 잠금 정책은 보내지 않는다
  ASSERT_EQ(body["camera_rules"].size(), 2u);
  EXPECT_EQ(body["camera_rules"][1]["scope"], "camera");
  EXPECT_EQ(body["camera_rules"][1]["target"], "a");
  EXPECT_EQ(body["camera_rules"][1]["allow"], 4);
  EXPECT_EQ(p->dirtyCount(), 0);
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S12-notice"))->isVisible());
  EXPECT_EQ(p->noticeText(), QStringLiteral("적용됨 · 끊긴 세션 없음 · 감사 기록"));
}

TEST_F(RolesPageTest, ReductionNeedsDangerConfirm) {
  auto p = page();
  QTest::mouseClick(cell(p.get(), 0, 0), Qt::LeftButton);  // 전체 · 라이브 허용 → 거부
  EXPECT_EQ(cell(p.get(), 0, 0)->property("cell").toString(), QStringLiteral("deny"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S12-06-cut"))->text().contains(QStringLiteral("권한이 줄어듭니다")));
  auto* dlg = applyToDanger(p.get());
  ASSERT_NE(dlg, nullptr);
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->reasonEdit()->setText(QStringLiteral("퇴사자 정리"));
  dlg->nameEdit()->setText(QStringLiteral("정문 관제요원"));
  ASSERT_TRUE(dlg->executeButton()->isEnabled());
  QTest::mouseClick(dlg->executeButton(), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return status(p.get()) == QStringLiteral("saved"); }));
  const json body = http_.requests("PUT", QStringLiteral("/api/v1/roles/op")).front().json();
  EXPECT_EQ(body["reason"], "퇴사자 정리");
  EXPECT_EQ(body["camera_rules"][0]["deny"], 1);
  EXPECT_EQ(body["camera_rules"][0]["allow"], 0);
}

TEST_F(RolesPageTest, PolicyEditsAndSaveFailureKeepsChanges) {
  put_status_ = 409;
  auto p = page();
  auto* ips = find<QLineEdit>(p.get(), QStringLiteral("S12-05-ip"));
  ips->setFocus();
  QTest::keyClicks(ips, QStringLiteral("10.0.1.0/24"));
  EXPECT_EQ(p->draft().allowed_ips, QStringList{QStringLiteral("10.0.1.0/24")});
  auto* sessions = find<QSpinBox>(p.get(), QStringLiteral("S12-05-sessions"));
  sessions->setValue(0);
  EXPECT_EQ(p->dirtyCount(), 2);
  auto* dlg = applyToDanger(p.get());  // 허용 IP 제한 = 축소
  ASSERT_NE(dlg, nullptr);
  dlg->reasonEdit()->setText(QStringLiteral("x"));
  dlg->nameEdit()->setText(QStringLiteral("정문 관제요원"));
  QTest::mouseClick(dlg->executeButton(), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return status(p.get()) == QStringLiteral("failed"); }));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S12-failed"))->isVisible());
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S12-failed-text"))->text().contains(QStringLiteral("충돌")));
  EXPECT_EQ(p->dirtyCount(), 2);
  QTest::mouseClick(find<QPushButton>(p.get(), QStringLiteral("S12-discard")), Qt::LeftButton);
  EXPECT_EQ(p->dirtyCount(), 0);
  EXPECT_EQ(ips->text(), QString());
  EXPECT_EQ(sessions->value(), 1);
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S12-failed"))->isVisible());
}

// spare 12 · PRD R8.6: 잠금 방식 · 유휴 잠금은 프로파일이 아니라 전체 보안 정책 — S12-05 에 프로파일별 칸(근무 시간 · 잠금 방식 ·
// 유휴 잠금)과 「서버 준비 중」 표시가 없고, 전체 정책 값을 읽기 전용 한 줄로 보인다. 저장 본문에도 프로파일별 잠금 키가 없다.
TEST_F(RolesPageTest, SessionPolicyIsGlobalNotPerProfile) {
  roles_["op"]["lock_mode"] = "screen";  // 옛 판처럼 프로파일에 실려 와도 쓰지 않는다
  roles_["op"]["idle_lock_minutes"] = 30;
  roles_["op"]["work_hours"] = "shift";
  auto p = page();
  for (const char* gone : {"S12-05-hours", "S12-05-lock", "S12-05-idle", "S12-05-pending"})
    EXPECT_EQ(p->findChild<QWidget*>(QString::fromLatin1(gone)), nullptr) << gone;
  auto* line = find<QLabel>(p.get(), QStringLiteral("S12-05-session-policy"));
  ASSERT_TRUE(waitFor([&] { return line->text().contains(QStringLiteral("5분")); })) << line->text().toStdString();
  EXPECT_TRUE(line->text().contains(QStringLiteral("조작 잠금"))) << line->text().toStdString();
  EXPECT_TRUE(line->text().contains(QStringLiteral("10분"))) << line->text().toStdString();  // 관리 세션
  EXPECT_EQ(line->textFormat(), Qt::PlainText);

  find<QSpinBox>(p.get(), QStringLiteral("S12-05-ptz"))->setValue(60);
  ASSERT_EQ(p->dirtyCount(), 1);
  QDialog* dlg = p->askSave();
  ASSERT_NE(dlg, nullptr);
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S12-07-apply")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return status(p.get()) == QStringLiteral("saved"); }));
  const json body = http_.requests("PUT", QStringLiteral("/api/v1/roles/op")).front().json();
  EXPECT_EQ(body["ptz_priority"], 60);
  for (const char* key : {"lock_mode", "idle_lock_minutes", "work_hours"}) EXPECT_FALSE(body.contains(key)) << key;
}

// 전체 보안 정책을 읽을 권한(system.config)이 없으면 값 대신 어디서 정하는지만 알린다
TEST_F(RolesPageTest, SessionPolicyWithoutSystemConfig) {
  policy_status_ = 403;
  auto p = page();
  auto* line = find<QLabel>(p.get(), QStringLiteral("S12-05-session-policy"));
  ASSERT_TRUE(waitFor([&] { return line->text().contains(QStringLiteral("system.config")); })) << line->text().toStdString();
  EXPECT_FALSE(line->text().contains(QStringLiteral("분 ·")));
}

TEST_F(RolesPageTest, UnlockPendingWithoutLockState) {
  auto p = page();
  EXPECT_TRUE(p->lockStatePending());
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S12-01-pending"))->isVisible());
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S12-01-unlock"))->isVisible());
  EXPECT_EQ(p->askUnlock(), nullptr);
}

TEST_F(RolesPageTest, UnlockLockedUserNeedsAckAndReason) {
  const qint64 until = (QDateTime::currentMSecsSinceEpoch() + 600000) * 1000;
  users_[0]["locked_until_us"] = until;
  users_[1]["locked_until_us"] = 0;
  auto p = page();
  EXPECT_FALSE(p->lockStatePending());
  EXPECT_TRUE(mark(p.get(), QStringLiteral("S12-01-status-u1")).startsWith(QStringLiteral("잠김")));
  p->selectUser(QStringLiteral("u1"));
  ASSERT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S12-01-unlock"))->isVisible());
  QDialog* dlg = p->askUnlock();
  ASSERT_NE(dlg, nullptr);
  auto* go = find<QPushButton>(dlg, QStringLiteral("S12-01-go"));
  EXPECT_FALSE(go->isEnabled());
  find<QCheckBox>(dlg, QStringLiteral("S12-01-ack"))->setChecked(true);
  EXPECT_FALSE(go->isEnabled());
  find<QLineEdit>(dlg, QStringLiteral("S12-01-reason"))->setText(QStringLiteral("전화 확인"));
  ASSERT_TRUE(go->isEnabled());
  QTest::mouseClick(go, Qt::LeftButton);
  // 이 서버에는 잠금 해제 엔드포인트가 없다(404) → 서버 준비 중
  ASSERT_TRUE(waitFor([&] { return p->lockStatePending(); }));
  EXPECT_EQ(http_.requests("POST", QStringLiteral("/api/v1/users/u1/unlock")).front().json()["reason"], "전화 확인");
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S12-01-pending"))->isVisible());
}

TEST_F(RolesPageTest, ResetPasswordShowsTemporaryPasswordOnce) {
  auto p = page();
  p->selectUser(QStringLiteral("u1"));
  QDialog* dlg = p->askReset();
  ASSERT_NE(dlg, nullptr);
  find<QCheckBox>(dlg, QStringLiteral("S12-01-ack"))->setChecked(true);
  find<QLineEdit>(dlg, QStringLiteral("S12-01-reason"))->setText(QStringLiteral("분실"));
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S12-01-go")), Qt::LeftButton);
  QDialog* temp = nullptr;
  ASSERT_TRUE(waitFor([&] { return (temp = p->findChild<QDialog*>(QStringLiteral("S12-01-temp"))) != nullptr; }));
  const QString shown = find<QLineEdit>(temp, QStringLiteral("S12-01-temp-password"))->text();
  const json body = http_.requests("POST", QStringLiteral("/api/v1/users/u1/password-reset")).front().json();
  EXPECT_EQ(body["reason"], "분실");
  EXPECT_EQ(QString::fromStdString(body["password"].get<std::string>()), shown);
  EXPECT_GE(shown.size(), 12);
  EXPECT_TRUE(mark(p.get(), QStringLiteral("S12-01-status-u1")).contains(QStringLiteral("비밀번호 변경")));
  EXPECT_EQ(p->noticeText(), QStringLiteral("park.op 비밀번호 초기화 · 감사 기록"));
}

TEST_F(RolesPageTest, AuditorProfileIsLocked) {
  auto p = page();
  p->selectRole(QStringLiteral("aud"));
  EXPECT_EQ(p->role(), QStringLiteral("aud"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S12-auditor"))->isVisible());
  EXPECT_FALSE(cell(p.get(), 0, 0)->isEnabled());
  EXPECT_FALSE(find<QCheckBox>(p.get(), QStringLiteral("S12-03-camera.manage"))->isEnabled());
  p->cycle(0, 0);
  EXPECT_EQ(p->dirtyCount(), 0);
  EXPECT_EQ(find<QComboBox>(p.get(), QStringLiteral("S12-06-user"))->currentData().toString(), QStringLiteral("u2"));
}

TEST_F(RolesPageTest, DirtyBlocksProfileSwitch) {
  auto p = page();
  p->cycle(1, 3);
  p->selectRole(QStringLiteral("aud"));
  EXPECT_EQ(p->role(), QStringLiteral("op"));
  p->revert();
  p->selectRole(QStringLiteral("aud"));
  EXPECT_EQ(p->role(), QStringLiteral("aud"));
}

TEST_F(RolesPageTest, MissingRolesEndpointIsServerPending) {
  roles_status_ = 404;
  RolesPage p({&rest_, nullptr});
  p.show();
  auto* state = find<ui::kit::ScreenState>(&p, QStringLiteral("S12-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::ServerPending; }));
  EXPECT_EQ(state->property("screenState").toString(), QStringLiteral("server_pending"));
}

TEST_F(RolesPageTest, ForbiddenRolesIsNoPermission) {
  roles_status_ = 403;
  RolesPage p({&rest_, nullptr});
  p.show();
  auto* state = find<ui::kit::ScreenState>(&p, QStringLiteral("S12-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::NoPermission; }));
}

TEST(RolesInstall, RegistersSettingsPage) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installRoles(ctx);
  EXPECT_TRUE(window.settingsPageIds().contains(QStringLiteral("roles")));
  EXPECT_EQ(window.settingsPage(QStringLiteral("roles")), nullptr);  // 처음 열 때 만든다
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("roles")}});
  auto* page = qobject_cast<RolesPage*>(window.settingsPage(QStringLiteral("roles")));
  ASSERT_NE(page, nullptr);
  EXPECT_EQ(page->objectName(), QStringLiteral("S12"));
  // 로그인 전(권한 없음) = 읽기 전용 · 저장 숨김
  EXPECT_TRUE(page->readOnly());
  EXPECT_FALSE(page->findChild<QPushButton*>(QStringLiteral("S12-save"))->isVisibleTo(page));
}

// spare 16(보안): 사용자 · 권한 페이지는 한 번 만들어지면 로그아웃 뒤에도 앞 사용자의 목록이 남았다(V8 과 같은 꼴).
// 로그아웃하면 페이지를 버리고, 다음 사용자가 열 때 그 사용자 권한으로 새로 읽는다 — 관리자 → 로그아웃 → 관제요원: 목록 없음.
TEST(RolesInstall, LogoutDropsPreviousUsersPage) {
  test::tempDataDir();
  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  json permissions = json::array({"role.manage", "user.manage"});
  bool admin = true;
  http.route("POST", "/api/v1/auth/login", [&](const auto&) {
    return Response::json(200, {{"token", "tok"},
                                {"user", {{"id", admin ? "u0" : "u9"}, {"username", admin ? "admin1" : "operator1"}}},
                                {"permissions", permissions},
                                {"cluster", {{"nodes", json::array({{{"id", "A"},
                                                                     {"url", http.url().toString().toStdString()},
                                                                     {"media", "tls://127.0.0.1:1"},
                                                                     {"role", "active"}}})}}}});
  });
  http.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
  http.route("GET", "/api/v1/roles", [&](const auto&) {
    if (!admin) return Response::error(403, QStringLiteral("forbidden"), QStringLiteral("권한 없음"));
    return Response::json(200, json::array({{{"id", "op"}, {"name", "정문 관제요원"}, {"global", json::array()}, {"camera_rules", json::array()}}}));
  });
  http.route("GET", "/api/v1/users", [&](const auto&) {
    if (!admin) return Response::error(403, QStringLiteral("forbidden"), QStringLiteral("권한 없음"));
    return Response::json(200, json::array({{{"id", "u1"}, {"username", "park.op"}, {"display_name", "박관제"}, {"roles", {"op"}}, {"enabled", true}}}));
  });
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installLogin(ctx);  // 로그아웃 때 만든 설정 페이지 · 도구 창을 버리는 곳(공용)
  screens::installRoles(ctx);
  window.show();  // 페이지는 보일 때(showEvent) 목록을 읽는다
  const auto login = [&] {
    session.login({http.url().toString()}, QStringLiteral("x"), QStringLiteral("pw"));
    return waitFor([&] { return session.state() == net::SessionManager::State::Online; });
  };
  const auto listed = [](QWidget* page) {
    auto* list = page->findChild<QListWidget*>(QStringLiteral("S12-01-list"));
    QStringList out;
    for (int i = 0; list && i < list->count(); ++i) out << list->item(i)->data(Qt::UserRole).toString();  // 행은 위젯 — 사용자 id 로 센다
    return out.join(QLatin1Char('|'));
  };
  ASSERT_TRUE(login());
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("roles")}});
  QPointer<QWidget> first = window.settingsPage(QStringLiteral("roles"));
  ASSERT_NE(first, nullptr);
  ASSERT_TRUE(waitFor([&] { return listed(first).contains(QStringLiteral("u1")); })) << listed(first).toStdString();

  session.logout();
  EXPECT_EQ(window.settingsPage(QStringLiteral("roles")), nullptr);  // 다음에 열 때 새로 만든다
  EXPECT_TRUE(window.settingsPageIds().contains(QStringLiteral("roles")));  // 목록 자리는 그대로
  QTest::qWait(50);
  EXPECT_TRUE(first.isNull());  // 앞 사용자의 페이지는 버렸다

  admin = false;
  permissions = json::array({"live.view"});
  ASSERT_TRUE(login());
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("roles")}});
  QWidget* second = window.settingsPage(QStringLiteral("roles"));
  ASSERT_NE(second, nullptr);
  ASSERT_TRUE(waitFor([&] { return http.requests("GET", QStringLiteral("/api/v1/users")).size() >= 2; }));
  QTest::qWait(100);
  EXPECT_FALSE(listed(second).contains(QStringLiteral("u1"))) << listed(second).toStdString();
}
