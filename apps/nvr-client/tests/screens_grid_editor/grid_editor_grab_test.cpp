// 그리드 편집(S2) 와이어프레임 대조용 화면 — 캔버스(GridEditor.dc.html)의 처음 상태와 같은 가짜 데이터로 1440×900 주 창에
// 편집 화면을 띄운다. NVR_TEST_GRAB_DIR=<폴더> 면 상태마다 PNG 를 남긴다(scripts/e2e-compare.ps1 -Client 로 나란히 비교).
// 폴더가 없어도 같은 화면을 띄워 모양의 계약(요소 · 글 · 상태 기호)을 단언한다.
#include <QAction>
#include <QApplication>
#include <QLabel>
#include <QPushButton>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "layout/layout_model.h"
#include "screens/grid_editor/grid_canvas.h"
#include "screens/grid_editor/grid_editor.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::grid_editor;

namespace {

// 캔버스 renderVals 의 camNames — 카메라 id 를 이름과 같게 두어 REST 없이도 이름이 보이게 한다
const char* const kCams[] = {"정문 PTZ-01",    "BulletCam1",      "DomeCam3",        "로비 DomeCam1",
                             "로비 DomeCam2",  "복도 DomeCam4",   "별관 BulletCam5", "주차 BulletCam6",
                             "주차 BulletCam7", "지하 DomeCam8", "후문 BulletCam9"};

class GridEditorGrabTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    // 탭 4개 — 정문 감시(편집 대상 · 15초) · 주차장 15초 · 야간 순찰 30초 · 본관 1층(순환 제외)
    tab = model.addTab(QStringLiteral("정문 감시"));
    model.setGridSize(tab, 4, 4);
    model.mergeCells(tab, QRect(0, 0, 2, 2));
    const QList<QPoint> anchors = {{0, 0}, {2, 0}, {3, 0}, {2, 1}, {3, 1}, {0, 2}, {1, 2}, {2, 2}, {3, 2}, {0, 3}, {1, 3}};
    for (int i = 0; i < anchors.size(); ++i)
      model.setCellCamera(tab, anchors[i].y(), anchors[i].x(), QString::fromUtf8(kCams[i]));
    model.addTab(QStringLiteral("주차장"));
    const QString night = model.addTab(QStringLiteral("야간 순찰"));
    model.setTabDwell(night, 30);
    const QString main = model.addTab(QStringLiteral("본관 1층"));
    model.setTabInRotation(main, false);
    model.setVersion(7);
    window.resize(1440, 900);
    window.appBar()->setCrumb(QStringLiteral("관제센터 A"));
    window.appBar()->setUser(QStringLiteral("admin"));
  }

  GridEditor* open() {
    screens::installGridEditor({nullptr, nullptr, &model, nullptr, &registry, &window, nullptr, nullptr, &host});
    window.show();
    EXPECT_TRUE(QTest::qWaitForWindowExposed(&window));
    host.invoke(QStringLiteral("grid.edit"), {{QStringLiteral("tab"), tab}});
    return window.findChild<GridEditor*>(QStringLiteral("S2"));
  }

  void grab(const QString& name) {
    const QString dir = qEnvironmentVariable("NVR_TEST_GRAB_DIR");
    QApplication::processEvents();
    if (!dir.isEmpty()) window.grab().save(dir + QStringLiteral("/") + name);
  }

  layout::LayoutModel model;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host{&window, &registry};
  QString tab;
};

}  // namespace

TEST_F(GridEditorGrabTest, CanvasStartStateAndToastAndConfirm) {
  GridEditor* e = open();
  ASSERT_NE(e, nullptr);
  // 캔버스 처음 상태: 오른쪽 아래 2×2 자리 선택
  e->canvas()->selectArea(QRect(2, 2, 2, 2));
  EXPECT_EQ(e->findChild<QLabel*>(QStringLiteral("S2-03-count"))->text(), QStringLiteral("선택 4칸"));
  EXPECT_EQ(e->findChild<QLabel*>(QStringLiteral("S2-08-summary"))->text(), QStringLiteral("4×4 · 칸 13 · 병합 1"));
  EXPECT_EQ(e->canvas()->cellWidget(3, 3)->accessibleName(), QStringLiteral("4행 4열 칸 · 빈 칸 · 선택됨"));
  grab(QStringLiteral("s2-start.png"));

  // 병합 → 되돌리기 토스트 · 바꾼 내용 1건
  e->mergeSelection();
  ASSERT_NE(e->lastToast(), nullptr);
  grab(QStringLiteral("s2-merged.png"));

  // 취소 → 확인 줄
  e->requestCancel();
  ASSERT_TRUE(e->findChild<QWidget*>(QStringLiteral("S2-08-confirm"))->isVisible());
  grab(QStringLiteral("s2-confirm.png"));

  ui::ThemeManager::instance().setTheme(ui::Theme::Light);
  grab(QStringLiteral("s2-confirm-light.png"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}
