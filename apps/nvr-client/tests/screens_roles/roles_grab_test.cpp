// 캔버스 대조용 그림(S12) — NVR_GRAB_DIR 가 있을 때만 돈다(없으면 건너뜀). QT_QPA_PLATFORM=offscreen 에서 메인 창(AppBar 포함)을
// 1440×900 으로 띄우고 캔버스와 같은 가짜 데이터 · 같은 처음 상태(최관제 선택 · 101호 라이브 거부 1건 저장 안 됨)를 찍는다.
//   roles-window.png  : 메인 창 전체(scripts/e2e-compare.ps1 -Board S12 -Client …)
//   roles-save.png    : 저장 확인 창(-State '{"dlg":"save"}')
//   roles-danger.png  : 권한 축소 [적용] 뒤 위험 확인(2단계 — 캔버스에 없음)
//   roles-unlock.png  : 잠금 해제 확인 창(-State '{"dlg":"unlock"}')
//   roles-reset.png   : 비밀번호 초기화 확인 창(-State '{"dlg":"reset"}')
//   roles-temp.png    : 임시 비밀번호 창(-State '{"dlg":"temp"}')
//   roles-window-light.png : 라이트 테마
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QPushButton>
#include <QTest>
#include <gtest/gtest.h>

#include "net/rest_client.h"
#include "screens/roles/roles_page.h"
#include "screens_roles/roles_canvas_data.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::roles;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;

namespace {

void settle() {
  for (int i = 0; i < 5; ++i) QApplication::processEvents();
}

QImage grabDialog(QDialog* dlg) {
  dlg->show();
  EXPECT_TRUE(QTest::qWaitForWindowExposed(dlg));
  settle();
  return dlg->grab().toImage();
}

}  // namespace

TEST(RolesGrab, CanvasStates) {
  const QString dir = qEnvironmentVariable("NVR_GRAB_DIR");
  if (dir.isEmpty()) GTEST_SKIP() << "NVR_GRAB_DIR 가 없다";
  QDir().mkpath(dir);
  test::tempDataDir();
  for (const ui::Theme theme : {ui::Theme::Dark, ui::Theme::Light}) {
    ui::ThemeManager::instance().setTheme(theme);
    FakeHttpServer http;
    ASSERT_TRUE(http.listen());
    test::roles_canvas::Data data;
    data.install(http);
    net::RestClient rest;
    rest.setBaseUrl(http.url());

    ui::MainWindow window;
    RolesPage* page = nullptr;
    window.addSettingsPage(QStringLiteral("roles"), QStringLiteral("사용자 · 권한"), QStringLiteral("보안"), [&]() -> QWidget* {
      page = new RolesPage({&rest, nullptr});
      QObject::connect(page, &RolesPage::notice, &window, [&window](const QString& t) { window.showNotice(t); });
      return page;
    });
    // 캔버스에는 도크가 없다 — 카메라 도크 자리 표시를 숨기고 설정 페이지만 본다(설정 목록 220 은 공용 셸이라 남는다)
    window.leftDock()->hide();
    window.rightDock()->hide();
    window.resize(1440, 900);
    window.show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(&window));
    ASSERT_TRUE(window.openSettingsPage(QStringLiteral("roles")));
    ASSERT_NE(page, nullptr);
    auto* state = page->findChild<ui::kit::ScreenState*>(QStringLiteral("S12-state"));
    ASSERT_TRUE(waitFor([&] { return state->state() == ui::kit::ScreenState::State::Ready && page->role() == QStringLiteral("gate"); }));
    page->selectUser(QStringLiteral("u-choi"));
    page->cycle(4, 0);
    page->cycle(4, 0);  // 101호 · BulletCam1 라이브: 없음 → 허용 → 거부
    ASSERT_EQ(page->dirtyCount(), 1);
    settle();
    const QString suffix = theme == ui::Theme::Light ? QStringLiteral("-light") : QString();
    ASSERT_TRUE(window.grab().save(dir + QStringLiteral("/roles-window%1.png").arg(suffix)));
    if (theme == ui::Theme::Light) break;

    QDialog* save = page->askSave();
    ASSERT_NE(save, nullptr);
    ASSERT_TRUE(grabDialog(save).save(dir + QStringLiteral("/roles-save.png")));
    // 권한 축소 → [적용] 이 여는 2단계 위험 확인(캔버스에는 없다)
    QTest::mouseClick(save->findChild<QPushButton*>(QStringLiteral("S12-07-apply")), Qt::LeftButton);
    QDialog* danger = nullptr;
    ASSERT_TRUE(waitFor([&] { return (danger = page->findChild<QDialog*>(QStringLiteral("S12-07-danger"))) != nullptr; }));
    ASSERT_TRUE(grabDialog(danger).save(dir + QStringLiteral("/roles-danger.png")));
    danger->reject();
    settle();

    QDialog* unlock = page->askUnlock();
    ASSERT_NE(unlock, nullptr);
    ASSERT_TRUE(grabDialog(unlock).save(dir + QStringLiteral("/roles-unlock.png")));
    unlock->reject();
    settle();

    QDialog* reset = page->askReset();
    ASSERT_NE(reset, nullptr);
    ASSERT_TRUE(grabDialog(reset).save(dir + QStringLiteral("/roles-reset.png")));
    reset->reject();
    settle();

    page->showTempPassword(QStringLiteral("choi.op"), QStringLiteral("Tq7-#m2K-9xa"));
    QDialog* temp = nullptr;
    ASSERT_TRUE(waitFor([&] { return (temp = page->findChild<QDialog*>(QStringLiteral("S12-01-temp"))) != nullptr; }));
    ASSERT_TRUE(grabDialog(temp).save(dir + QStringLiteral("/roles-temp.png")));
    temp->accept();
    settle();
  }
}
