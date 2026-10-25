// S12 캔버스(Roles.dc.html) DCLogic 핸들러별 상태 전환 시험 — 캔버스와 같은 가짜 데이터(roles_canvas_data.h)로
// c.cycle · revert · openSave → applySave(권한 축소면 위험 확인 2단계) · closeDlg · openUnlock / openReset → toggleAck → applyAcct
// (잠금 해제됨 · 방금 / 임시 비밀번호) · u.pick · pc.pick 과 모양 규칙(상태 칩 · 깨끗하면 흐린 [저장] 만 · 상태 아이콘 · 권한 비활성 +
// 툴팁 · 서버 전환 중 변경 잠김 · 전환 뒤 다시 보냄)을 본다.
#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTest>
#include <QToolButton>
#include <gtest/gtest.h>

#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/roles/roles_page.h"
#include "screens/roles/roles_widgets.h"
#include "screens_roles/roles_canvas_data.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/help_button.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/screen_state.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::roles;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

// 행: 0 전체 · 1 본관동 · 2 정문 · 3 정문 PTZ-01 · 4 101호 · BulletCam1 · 5 1층 로비 · 6 로비 DomeCam1 · 7 별관동 · 8 주차장 · 9 그룹
constexpr int kBullet = 4;
constexpr int kLive = 0, kPlayback = 1, kExport = 2;

class RolesCanvasTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    data_.install(http_);
    rest_.setBaseUrl(http_.url());
  }

  std::unique_ptr<RolesPage> page(net::SessionManager* session = nullptr) {
    auto p = std::make_unique<RolesPage>(RolesPage::Deps{&rest_, session});
    p->resize(1440, 860);
    p->show();
    auto* state = p->findChild<ui::kit::ScreenState*>(QStringLiteral("S12-state"));
    EXPECT_TRUE(waitFor([&] { return state->state() == SState::Ready && !p->role().isEmpty(); }, 10000));
    return p;
  }

  template <class T = QWidget>
  static T* find(QObject* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static PermCell* cell(QWidget* root, int row, int bit) {
    return find<PermCell>(root, QStringLiteral("S12-04-cell-%1-%2").arg(row).arg(bit));
  }
  static QString saveState(QWidget* root) { return find<QWidget>(root, QStringLiteral("S12-status"))->property("saveState").toString(); }
  static StatusMark* mark(QWidget* root, const QString& name) { return find<StatusMark>(root, name); }
  static QPushButton* button(QObject* root, const QString& name) { return find<QPushButton>(root, name); }

  FakeHttpServer http_;
  net::RestClient rest_;
  test::roles_canvas::Data data_;
};

}  // namespace

TEST_F(RolesCanvasTest, OpensLikeCanvas) {
  auto p = page();
  EXPECT_EQ(p->role(), QStringLiteral("gate"));  // 사용자 정의 프로파일이 먼저
  ASSERT_EQ(p->rows().size(), 10);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-04-row-4"))->text(), QStringLiteral("101호 · BulletCam1"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-04-row-9"))->text(), QStringLiteral("그룹 · Group1 정문 감시"));
  // 캔버스 base: 본관동 허용 · 하위 상속 · BulletCam1 재생 거부 · 그룹 라이브 허용
  EXPECT_EQ(cell(p.get(), 1, kLive)->cellState(), QStringLiteral("allow"));
  EXPECT_EQ(cell(p.get(), 3, kLive)->cellState(), QStringLiteral("inherit"));
  EXPECT_EQ(cell(p.get(), 3, kLive)->shown(), Mark::Allow);
  EXPECT_EQ(cell(p.get(), kBullet, kPlayback)->cellState(), QStringLiteral("deny"));
  EXPECT_EQ(cell(p.get(), 9, kLive)->cellState(), QStringLiteral("allow"));
  EXPECT_EQ(cell(p.get(), 0, kLive)->cellState(), QStringLiteral("none"));
  // 깨끗한 처음: 칩 · 되돌리기 없이 흐린 [저장] 만
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S12-status"))->isVisible());
  EXPECT_FALSE(button(p.get(), QStringLiteral("S12-revert"))->isVisible());
  EXPECT_TRUE(button(p.get(), QStringLiteral("S12-save"))->isVisible());
  EXPECT_FALSE(button(p.get(), QStringLiteral("S12-save"))->isEnabled());
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S12-notice"))->isVisible());
  // 사용자 상태 — 아이콘 + 글(글리프 없음)
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-01-count"))->text(), QStringLiteral("8"));
  StatusMark* choi = mark(p.get(), QStringLiteral("S12-01-status-u-choi"));
  EXPECT_TRUE(choi->text().startsWith(QStringLiteral("잠김 · 5회 실패 · ")));
  EXPECT_EQ(choi->sym(), StatusMark::Sym::Bad);
  StatusMark* vendor = mark(p.get(), QStringLiteral("S12-01-status-u-vendor"));
  EXPECT_TRUE(vendor->text().startsWith(QStringLiteral("계정 만료 ")));
  EXPECT_EQ(vendor->tone(), Tone::Warn);
  // 프로파일 메타(캔버스: 기본 · 기본 · 영상 없음 · 사용자 정의 · n명 · 기본 · audit.view)
  auto* profiles = find<QListWidget>(p.get(), QStringLiteral("S12-02-list"));
  ASSERT_EQ(profiles->count(), 6);
  EXPECT_EQ(profiles->item(1)->data(Qt::AccessibleTextRole).toString(), QStringLiteral("보안관리자 · 기본 · 영상 없음"));
  EXPECT_EQ(profiles->item(4)->data(Qt::AccessibleTextRole).toString(), QStringLiteral("정문 관제요원 · 사용자 정의 · 3명"));
  EXPECT_EQ(profiles->item(5)->data(Qt::AccessibleTextRole).toString(), QStringLiteral("감사자 · 기본 · audit.view"));
  EXPECT_EQ(profiles->currentRow(), 4);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-meta"))->text(), QStringLiteral("사용자 3 · 사용자 정의"));
  // ? 도움말: 화면 · S12-01 ~ S12-06(머리줄 6 + 화면 1)
  EXPECT_GE(p->findChildren<ui::HelpButton*>().size(), 7);
  // 미리보기 사용자 = 이 프로파일을 가진 첫 사용자 · 프로파일 이름까지
  EXPECT_EQ(find<QComboBox>(p.get(), QStringLiteral("S12-06-user"))->currentText(),
            QStringLiteral("박관제 (park.op) · 정문 관제요원 + 관제요원"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-06-cut"))->text(), QStringLiteral("변경 없음"));
}

TEST_F(RolesCanvasTest, CycleGoesNoneAllowDenyAndClearsNotice) {
  auto p = page();
  // 먼저 저장해 알림을 띄운다
  p->cycle(kBullet, kExport);
  QDialog* dlg = p->askSave();
  ASSERT_NE(dlg, nullptr);
  QTest::mouseClick(button(dlg, QStringLiteral("S12-07-apply")), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return saveState(p.get()) == QStringLiteral("saved") && !p->noticeText().isEmpty(); }));
  EXPECT_EQ(p->noticeText(), QStringLiteral("적용됨 · 끊긴 세션 없음 · 감사 기록"));
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-notice"))->sym(), StatusMark::Sym::Ok);

  // c.cycle: 없음 → 허용(알림 지움 · 점선 · 저장 안 됨 1건)
  PermCell* c = cell(p.get(), kBullet, kLive);
  EXPECT_EQ(c->cellState(), QStringLiteral("inherit"));
  QTest::mouseClick(c, Qt::LeftButton);
  EXPECT_EQ(c->cellState(), QStringLiteral("allow"));
  EXPECT_TRUE(c->changed());
  EXPECT_TRUE(p->noticeText().isEmpty());
  EXPECT_EQ(saveState(p.get()), QStringLiteral("dirty"));
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-status"))->text(), QStringLiteral("저장 안 됨 · 1건"));
  EXPECT_TRUE(button(p.get(), QStringLiteral("S12-revert"))->isVisible());
  EXPECT_TRUE(button(p.get(), QStringLiteral("S12-save"))->isEnabled());
  EXPECT_TRUE(c->accessibleName().endsWith(QStringLiteral("· 저장 전 변경")));
  // 허용 → 거부(키보드 Space)
  c->setFocus();
  QTest::keyClick(c, Qt::Key_Space);
  EXPECT_EQ(c->cellState(), QStringLiteral("deny"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-06-cut"))->text(), QStringLiteral("권한이 줄어듭니다 · 열린 영상은 서버가 즉시 끊습니다"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-06-cut"))->property("tone").toString(), QStringLiteral("bad"));
  // 거부 → 없음(저장 전과 같아짐)
  QTest::mouseClick(c, Qt::LeftButton);
  EXPECT_EQ(c->cellState(), QStringLiteral("inherit"));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
}

TEST_F(RolesCanvasTest, RevertRestoresBaseAndClearsNotice) {
  auto p = page();
  p->cycle(kBullet, kLive);
  p->cycle(kBullet, kLive);  // 캔버스 처음 상태: 101호 라이브 거부 1건
  ASSERT_EQ(p->dirtyCount(), 1);
  QTest::mouseClick(button(p.get(), QStringLiteral("S12-revert")), Qt::LeftButton);
  EXPECT_EQ(p->dirtyCount(), 0);
  EXPECT_EQ(cell(p.get(), kBullet, kLive)->cellState(), QStringLiteral("inherit"));
  EXPECT_FALSE(button(p.get(), QStringLiteral("S12-revert"))->isVisible());
  EXPECT_TRUE(p->noticeText().isEmpty());
}

TEST_F(RolesCanvasTest, ReductionSaveGoesThroughDangerStep) {
  auto p = page();
  p->cycle(kBullet, kLive);
  p->cycle(kBullet, kLive);
  QDialog* dlg = p->askSave();
  ASSERT_NE(dlg, nullptr);
  EXPECT_EQ(dlg->objectName(), QStringLiteral("S12-07"));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S12-07-title"))->text(), QStringLiteral("권한 변경 적용 · 정문 관제요원"));
  EXPECT_EQ(find<QWidget>(dlg, QStringLiteral("S12-07-diff"))->property("text").toString(),
            QStringLiteral("101호 · BulletCam1 · 라이브 : 없음 → 거부"));
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S12-07-cut"))->property("tone").toString(), QStringLiteral("bad"));
  // 끊길 세션 목록은 서버 준비 중(계약 없음) — 표시와 ? 가 있다
  EXPECT_EQ(find<QWidget>(dlg, QStringLiteral("S12-07-sessions"))->property("screenState").toString(), QStringLiteral("server_pending"));
  QTest::mouseClick(button(dlg, QStringLiteral("S12-07-apply")), Qt::LeftButton);
  auto* danger = p->findChild<ui::kit::DangerConfirm*>(QStringLiteral("S12-07-danger"));
  ASSERT_NE(danger, nullptr);
  EXPECT_FALSE(danger->executeButton()->isEnabled());
  EXPECT_TRUE(http_.requests("PUT", QStringLiteral("/api/v1/roles/gate")).isEmpty());
  danger->reasonEdit()->setText(QStringLiteral("101호 공사"));
  danger->nameEdit()->setText(QStringLiteral("정문 관제요원"));
  ASSERT_TRUE(danger->executeButton()->isEnabled());
  QTest::mouseClick(danger->executeButton(), Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return saveState(p.get()) == QStringLiteral("saved") && !p->noticeText().isEmpty(); }));
  const json body = http_.requests("PUT", QStringLiteral("/api/v1/roles/gate")).front().json();
  EXPECT_EQ(body["reason"], "101호 공사");
  EXPECT_EQ(p->noticeText(), QStringLiteral("적용됨 · 회수된 영상 세션은 서버가 끊음 · 감사 기록"));
  EXPECT_EQ(cell(p.get(), kBullet, kLive)->cellState(), QStringLiteral("deny"));
  EXPECT_FALSE(cell(p.get(), kBullet, kLive)->changed());
}

TEST_F(RolesCanvasTest, CloseAndCancelKeepDraft) {
  auto p = page();
  p->cycle(kBullet, kExport);
  QDialog* dlg = p->askSave();
  ASSERT_NE(dlg, nullptr);
  QTest::mouseClick(find<QToolButton>(dlg, QStringLiteral("S12-07-close")), Qt::LeftButton);
  EXPECT_FALSE(dlg->isVisible());
  dlg = p->askSave();
  ASSERT_NE(dlg, nullptr);
  QTest::mouseClick(button(dlg, QStringLiteral("S12-07-cancel")), Qt::LeftButton);
  EXPECT_EQ(p->dirtyCount(), 1);
  EXPECT_TRUE(http_.requests("PUT", QStringLiteral("/api/v1/roles/gate")).isEmpty());
}

TEST_F(RolesCanvasTest, UnlockNeedsAckThenShowsJustUnlocked) {
  auto p = page();
  // u.pick
  auto* list = find<QListWidget>(p.get(), QStringLiteral("S12-01-list"));
  QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(5)).center());
  EXPECT_EQ(p->user(), QStringLiteral("u-choi"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-01-id"))->text(), QStringLiteral("choi.op"));
  ASSERT_TRUE(button(p.get(), QStringLiteral("S12-01-unlock"))->isVisible());
  EXPECT_TRUE(button(p.get(), QStringLiteral("S12-01-edit"))->isVisible());
  QDialog* dlg = p->askUnlock();
  ASSERT_NE(dlg, nullptr);
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S12-01-dialog-title"))->text(), QStringLiteral("잠금 해제 · 최관제 (choi.op)"));
  auto* go = button(dlg, QStringLiteral("S12-01-go"));
  EXPECT_FALSE(go->isEnabled());
  find<QCheckBox>(dlg, QStringLiteral("S12-01-ack"))->setChecked(true);  // toggleAck
  EXPECT_FALSE(go->isEnabled());                                          // 사유도 필수
  find<QLineEdit>(dlg, QStringLiteral("S12-01-reason"))->setText(QStringLiteral("전화 확인"));
  ASSERT_TRUE(go->isEnabled());
  QTest::mouseClick(go, Qt::LeftButton);
  ASSERT_TRUE(waitFor([&] { return !p->noticeText().isEmpty(); }));
  EXPECT_EQ(p->noticeText(), QStringLiteral("choi.op 잠금 해제 · 감사 기록"));
  EXPECT_EQ(http_.requests("POST", QStringLiteral("/api/v1/users/u-choi/unlock")).front().json()["reason"], "전화 확인");
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-01-status-u-choi"))->text(), QStringLiteral("잠금 해제됨 · 방금"));
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-01-status"))->text(), QStringLiteral("잠금 해제됨 · 방금"));
  EXPECT_FALSE(button(p.get(), QStringLiteral("S12-01-unlock"))->isVisible());
}

TEST_F(RolesCanvasTest, ResetShowsTemporaryPasswordOnce) {
  auto p = page();
  p->selectUser(QStringLiteral("u-park"));
  QDialog* dlg = p->askReset();
  ASSERT_NE(dlg, nullptr);
  EXPECT_EQ(find<QLabel>(dlg, QStringLiteral("S12-01-dialog-title"))->text(), QStringLiteral("비밀번호 초기화 · 박관제 (park.op)"));
  find<QCheckBox>(dlg, QStringLiteral("S12-01-ack"))->setChecked(true);
  find<QLineEdit>(dlg, QStringLiteral("S12-01-reason"))->setText(QStringLiteral("분실"));
  QTest::mouseClick(button(dlg, QStringLiteral("S12-01-go")), Qt::LeftButton);
  QDialog* temp = nullptr;
  ASSERT_TRUE(waitFor([&] { return (temp = p->findChild<QDialog*>(QStringLiteral("S12-01-temp"))) != nullptr; }));
  EXPECT_EQ(find<QLabel>(temp, QStringLiteral("S12-01-temp-title"))->text(), QStringLiteral("임시 비밀번호 · park.op"));
  const QString shown = find<QLineEdit>(temp, QStringLiteral("S12-01-temp-password"))->text();
  const json body = http_.requests("POST", QStringLiteral("/api/v1/users/u-park/password-reset")).front().json();
  EXPECT_EQ(QString::fromStdString(body["password"].get<std::string>()), shown);
  EXPECT_EQ(body["reason"], "분실");
  EXPECT_EQ(p->noticeText(), QStringLiteral("park.op 비밀번호 초기화 · 감사 기록"));
  EXPECT_EQ(mark(temp, QStringLiteral("S12-01-temp-warn"))->sym(), StatusMark::Sym::Warn);
  QTest::mouseClick(button(temp, QStringLiteral("S12-01-temp-close")), Qt::LeftButton);
  EXPECT_TRUE(waitFor([&] { return p->findChild<QDialog*>(QStringLiteral("S12-01-temp")) == nullptr; }));
}

TEST_F(RolesCanvasTest, PreviewCameraSegmentPicks) {
  auto p = page();
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S12-06-seg"))->isVisible());
  EXPECT_FALSE(find<QComboBox>(p.get(), QStringLiteral("S12-06-camera"))->isVisible());
  auto* bullet = find<QAbstractButton>(p.get(), QStringLiteral("S12-06-cam-4"));
  EXPECT_EQ(bullet->text(), QStringLiteral("BulletCam1"));
  QTest::mouseClick(bullet, Qt::LeftButton);  // pc.pick
  EXPECT_EQ(p->previewCamera(), kBullet);
  EXPECT_TRUE(bullet->isChecked());
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-06-mark-1"))->text(), QStringLiteral("거부"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-06-src-1"))->text(), QStringLiteral("101호 · BulletCam1 · 거부 우선 · 정문 관제요원"));
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-06-mark-0"))->text(), QStringLiteral("허용"));
  // 저장 전 변경 반영
  p->cycle(kBullet, kLive);
  p->cycle(kBullet, kLive);
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-06-mark-0"))->text(), QStringLiteral("거부"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S12-06-src-0"))->text().endsWith(QStringLiteral(" · 변경됨")));
}

TEST_F(RolesCanvasTest, BuiltinAndAuditorProfilesAreLocked) {
  auto p = page();
  p->selectRole(QStringLiteral("operator"));
  ASSERT_EQ(p->role(), QStringLiteral("operator"));
  EXPECT_FALSE(cell(p.get(), 1, kLive)->isEnabled());
  EXPECT_TRUE(cell(p.get(), 1, kLive)->toolTip().contains(QStringLiteral("기본 프로파일은 고칠 수 없음")));
  p->cycle(1, kLive);
  EXPECT_EQ(p->dirtyCount(), 0);
  p->selectRole(QStringLiteral("auditor"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S12-auditor"))->isVisible());
  EXPECT_FALSE(find<QCheckBox>(p.get(), QStringLiteral("S12-03-camera.manage"))->isEnabled());
}

TEST_F(RolesCanvasTest, SwitchingLocksEditsAndResendsAfter) {
  auto p = page();
  p->onSessionState(net::SessionManager::State::Reconnecting);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("switching"));
  EXPECT_EQ(mark(p.get(), QStringLiteral("S12-status"))->sym(), StatusMark::Sym::Switching);
  EXPECT_FALSE(cell(p.get(), kBullet, kLive)->isEnabled());
  p->cycle(kBullet, kLive);
  EXPECT_EQ(p->dirtyCount(), 0);
  EXPECT_FALSE(button(p.get(), QStringLiteral("S12-01-reset"))->isEnabled());
  p->onSessionState(net::SessionManager::State::Online);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));

  // 저장 중에 서버 전환이 시작되어 503 → 변경 유지 · 전환 뒤 같은 내용을 다시 보낸다
  data_.put_status = 503;
  p->cycle(kBullet, kExport);
  QDialog* dlg = p->askSave();
  ASSERT_NE(dlg, nullptr);
  QTest::mouseClick(button(dlg, QStringLiteral("S12-07-apply")), Qt::LeftButton);
  p->onSessionState(net::SessionManager::State::Reconnecting);
  ASSERT_TRUE(waitFor([&] { return !http_.requests("PUT", QStringLiteral("/api/v1/roles/gate")).isEmpty() && !find<QWidget>(p.get(), QStringLiteral("S12-failed"))->isHidden(); }));
  EXPECT_EQ(p->dirtyCount(), 1);
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S12-failed-text"))->text().contains(QStringLiteral("서버 전환 뒤 다시 보냄")));
  data_.put_status = 200;
  p->onSessionState(net::SessionManager::State::Online);
  ASSERT_TRUE(waitFor([&] { return p->dirtyCount() == 0 && saveState(p.get()) == QStringLiteral("saved"); }));
  EXPECT_EQ(http_.requests("PUT", QStringLiteral("/api/v1/roles/gate")).size(), 2);
}

TEST_F(RolesCanvasTest, NoUserManageDisablesAccountButtonsWithTooltip) {
  net::SessionManager session;  // 로그인 전 = 권한 없음
  auto p = std::make_unique<RolesPage>(RolesPage::Deps{&rest_, &session});
  p->resize(1440, 860);
  p->show();
  auto* state = find<ui::kit::ScreenState>(p.get(), QStringLiteral("S12-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == SState::Ready && !p->role().isEmpty(); }));
  for (const char* name : {"S12-01-add", "S12-01-reset", "S12-01-edit"}) {
    auto* b = button(p.get(), QString::fromLatin1(name));
    EXPECT_TRUE(b->isVisible()) << name;  // 숨기지 않는다
    EXPECT_FALSE(b->isEnabled()) << name;
    EXPECT_TRUE(b->toolTip().contains(QStringLiteral("user.manage"))) << name;
  }
  EXPECT_EQ(p->askReset(), nullptr);
  EXPECT_TRUE(p->readOnly());
  EXPECT_EQ(saveState(p.get()), QStringLiteral("readonly"));
  EXPECT_FALSE(button(p.get(), QStringLiteral("S12-save"))->isVisibleTo(p.get()));
  EXPECT_TRUE(cell(p.get(), kBullet, kLive)->toolTip().contains(QStringLiteral("role.manage")));
}

TEST_F(RolesCanvasTest, AddUserKeepsAuditorAloneAndShowsPassword) {
  http_.route("POST", "/api/v1/users", [this](const FakeHttpServer::Request& req) {
    json u = req.json();
    u["id"] = "u-new";
    u.erase("password");
    u["must_change_password"] = true;
    data_.users.push_back(u);
    return Response::json(201, u);
  });
  auto p = page();
  QDialog* dlg = p->askAddUser();
  ASSERT_NE(dlg, nullptr);
  auto* go = button(dlg, QStringLiteral("S12-01-user-go"));
  EXPECT_FALSE(go->isEnabled());
  find<QLineEdit>(dlg, QStringLiteral("S12-01-user-name"))->setText(QStringLiteral("한관제"));
  find<QLineEdit>(dlg, QStringLiteral("S12-01-user-id"))->setText(QStringLiteral("han.op"));
  auto* gate = find<QCheckBox>(dlg, QStringLiteral("S12-01-user-role-gate"));
  auto* auditor = find<QCheckBox>(dlg, QStringLiteral("S12-01-user-role-auditor"));
  gate->setChecked(true);
  EXPECT_FALSE(auditor->isEnabled());  // 감사자는 다른 프로파일과 함께 줄 수 없다 — 비활성 + 툴팁
  EXPECT_TRUE(auditor->toolTip().contains(QStringLiteral("직무 분리")));
  ASSERT_TRUE(go->isEnabled());
  QTest::mouseClick(go, Qt::LeftButton);
  QDialog* temp = nullptr;
  ASSERT_TRUE(waitFor([&] { return (temp = p->findChild<QDialog*>(QStringLiteral("S12-01-temp"))) != nullptr; }));
  const json body = http_.requests("POST", QStringLiteral("/api/v1/users")).front().json();
  EXPECT_EQ(body["username"], "han.op");
  EXPECT_EQ(body["roles"], json::array({"gate"}));
  EXPECT_EQ(QString::fromStdString(body["password"].get<std::string>()), find<QLineEdit>(temp, QStringLiteral("S12-01-temp-password"))->text());
  EXPECT_EQ(p->noticeText(), QStringLiteral("han.op 추가 · 감사 기록"));
  // 만든 계정을 고른다(다시 불러온 목록에서)
  ASSERT_TRUE(waitFor([&] { return find<QListWidget>(p.get(), QStringLiteral("S12-01-list"))->count() == 9; }));
  EXPECT_EQ(p->user(), QStringLiteral("u-new"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S12-01-id"))->text(), QStringLiteral("han.op"));
}

TEST_F(RolesCanvasTest, EditUserShowsServerRefusal) {
  http_.route("PUT", "/api/v1/users/u-park", [](const auto&) {
    return Response::error(409, QStringLiteral("sod_conflict"), QStringLiteral("x"));
  });
  auto p = page();
  p->selectUser(QStringLiteral("u-park"));
  QDialog* dlg = p->askEditUser();
  ASSERT_NE(dlg, nullptr);
  EXPECT_EQ(find<QLineEdit>(dlg, QStringLiteral("S12-01-user-id"))->text(), QStringLiteral("park.op"));
  EXPECT_TRUE(find<QLineEdit>(dlg, QStringLiteral("S12-01-user-id"))->isReadOnly());
  EXPECT_TRUE(find<QCheckBox>(dlg, QStringLiteral("S12-01-user-role-gate"))->isChecked());
  find<QCheckBox>(dlg, QStringLiteral("S12-01-user-enabled"))->setChecked(false);
  QTest::mouseClick(button(dlg, QStringLiteral("S12-01-user-go")), Qt::LeftButton);
  auto* error = find<StatusMark>(dlg, QStringLiteral("S12-01-user-error"));
  ASSERT_TRUE(waitFor([&] { return error->isVisible(); }));
  EXPECT_TRUE(error->text().contains(QStringLiteral("직무 분리")));
  EXPECT_EQ(http_.requests("PUT", QStringLiteral("/api/v1/users/u-park")).front().json()["enabled"], false);
  EXPECT_TRUE(dlg->isVisible());
}
