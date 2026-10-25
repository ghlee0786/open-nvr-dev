// src/ui 셸(계약 5) 시험 — AppBar 배지 · 범위 전환 · 상세 팝업 · HelpButton · MainWindow 작업 공간
#include <QDockWidget>
#include <QFrame>
#include <QLabel>
#include <QMenu>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTableWidget>
#include <QTest>
#include <QToolButton>
#include <gtest/gtest.h>

#include "support/qt_test_util.h"
#include "ui/app_bar.h"
#include "ui/help_button.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::ui;

namespace {

class ShellTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ThemeManager::instance().setTheme(Theme::Dark);
  }
};

ResourceMetric metric(ResourceKind kind, double percent, QList<QPair<QString, QString>> items = {}) {
  ResourceMetric m;
  m.kind = kind;
  m.percent = percent;
  m.items = std::move(items);
  return m;
}

ResourceSnapshot snapshot(ResourceScope scope, QList<ResourceMetric> metrics) {
  ResourceSnapshot s;
  s.scope = scope;
  s.metrics = std::move(metrics);
  return s;
}

QToolButton* badge(const QWidget& bar, const char* kind) {
  return bar.findChild<QToolButton*>(QStringLiteral("badge") + QLatin1StringView(kind));
}

QString colorOf(const char* token) { return ThemeManager::instance().color(QString::fromLatin1(token)).name(); }

}  // namespace

TEST_F(ShellTest, BadgeSymbolsAndColorsFollowLevel) {
  AppBar bar;
  bar.setResources(snapshot(ResourceScope::ThisPc, {metric(ResourceKind::Cpu, 69), metric(ResourceKind::Gpu, 70),
                                                    metric(ResourceKind::Ram, 90), metric(ResourceKind::Disk, -1)}));
  EXPECT_EQ(badge(bar, "Cpu")->text(), QStringLiteral("CPU 69%"));
  EXPECT_EQ(badge(bar, "Gpu")->text(), QStringLiteral("GPU 70%"));
  EXPECT_EQ(badge(bar, "Ram")->text(), QStringLiteral("RAM 90%"));
  EXPECT_EQ(badge(bar, "Disk")->text(), QStringLiteral("디스크 —"));
  EXPECT_EQ(badge(bar, "Net")->text(), QStringLiteral("NET —"));  // 스냅샷에 없음 = 측정 불가
  EXPECT_TRUE(badge(bar, "Cpu")->styleSheet().contains(colorOf("tx2")));
  EXPECT_TRUE(badge(bar, "Gpu")->styleSheet().contains(colorOf("ev")));
  EXPECT_TRUE(badge(bar, "Ram")->styleSheet().contains(colorOf("rec")));
  EXPECT_TRUE(badge(bar, "Disk")->styleSheet().contains(colorOf("tx4")));
  // 색만으로 구분하지 않는다 — 주의 · 위험은 모양이 다른 아이콘(글리프가 아닌 SVG)과 접근 이름의 글자
  EXPECT_TRUE(badge(bar, "Cpu")->icon().isNull());
  EXPECT_FALSE(badge(bar, "Gpu")->icon().isNull());
  EXPECT_FALSE(badge(bar, "Ram")->icon().isNull());
  EXPECT_EQ(badgeIconName(70), QStringLiteral("triangle-fill"));
  EXPECT_EQ(badgeIconName(90), QStringLiteral("diamond-fill"));
  EXPECT_EQ(badgeIconName(69.9), QString());
  EXPECT_EQ(badgeIconName(-1), QString());
  EXPECT_EQ(badge(bar, "Gpu")->accessibleName(), QStringLiteral("GPU 70% 주의"));
  EXPECT_EQ(badge(bar, "Ram")->accessibleName(), QStringLiteral("RAM 90% 위험"));

  // 테마를 바꾸면 그 테마의 색으로 다시 칠한다
  ThemeManager::instance().setTheme(Theme::Light);
  EXPECT_TRUE(badge(bar, "Gpu")->styleSheet().contains(themeColor(Theme::Light, u"ev").name()));
  EXPECT_TRUE(badge(bar, "Ram")->styleSheet().contains(themeColor(Theme::Light, u"rec").name()));
}

TEST_F(ShellTest, ScopeSwitchShowsRememberedSnapshot) {
  AppBar bar;
  QSignalSpy spy(&bar, &AppBar::resourceScopeChanged);
  EXPECT_EQ(bar.resourceScope(), ResourceScope::ThisPc);
  bar.setResources(snapshot(ResourceScope::ThisPc, {metric(ResourceKind::Cpu, 50)}));
  bar.setResources(snapshot(ResourceScope::Server, {metric(ResourceKind::Cpu, 95)}));
  EXPECT_EQ(badge(bar, "Cpu")->text(), QStringLiteral("CPU 50%"));  // 다른 범위는 기억만

  bar.findChild<QToolButton*>(QStringLiteral("scopeServer"))->click();
  ASSERT_EQ(spy.count(), 1);
  EXPECT_EQ(spy.at(0).at(0).value<ResourceScope>(), ResourceScope::Server);
  EXPECT_EQ(bar.resourceScope(), ResourceScope::Server);
  EXPECT_EQ(badge(bar, "Cpu")->text(), QStringLiteral("CPU 95%"));

  bar.setResources(snapshot(ResourceScope::ThisPc, {metric(ResourceKind::Cpu, 30)}));
  EXPECT_EQ(badge(bar, "Cpu")->text(), QStringLiteral("CPU 95%"));

  bar.findChild<QToolButton*>(QStringLiteral("scopeThisPc"))->click();
  EXPECT_EQ(spy.count(), 2);
  EXPECT_EQ(badge(bar, "Cpu")->text(), QStringLiteral("CPU 30%"));
}

TEST_F(ShellTest, BadgeClickShowsDetailItems) {
  AppBar bar;
  bar.setResources(snapshot(ResourceScope::ThisPc,
                            {metric(ResourceKind::Cpu, 72, {{QStringLiteral("코어 0"), QStringLiteral("60%")},
                                                            {QStringLiteral("코어 1"), QStringLiteral("84%")}}),
                             metric(ResourceKind::Ram, 40, {{QStringLiteral("사용"), QStringLiteral("6.4 GB")}})}));
  EXPECT_EQ(bar.resourcePopup(), nullptr);
  badge(bar, "Cpu")->click();
  QFrame* popup = bar.resourcePopup();
  ASSERT_NE(popup, nullptr);
  EXPECT_TRUE(popup->isVisible());
  EXPECT_EQ(popup->objectName(), QStringLiteral("resourcePopup"));
  auto* table = popup->findChild<QTableWidget*>(QStringLiteral("popupTable"));
  ASSERT_NE(table, nullptr);
  ASSERT_EQ(table->rowCount(), 2);
  EXPECT_EQ(table->item(0, 0)->text(), QStringLiteral("코어 0"));
  EXPECT_EQ(table->item(1, 0)->text(), QStringLiteral("코어 1"));
  EXPECT_EQ(table->item(1, 1)->text(), QStringLiteral("84%"));
  EXPECT_TRUE(popup->findChild<QLabel*>(QStringLiteral("popupTitle"))->text().startsWith(QStringLiteral("CPU 72%")));

  // 열린 채로 새 값이 오면 다시 채운다
  bar.setResources(snapshot(ResourceScope::ThisPc,
                            {metric(ResourceKind::Cpu, 10, {{QStringLiteral("코어 0"), QStringLiteral("10%")}}),
                             metric(ResourceKind::Ram, 40, {{QStringLiteral("사용"), QStringLiteral("6.4 GB")}})}));
  EXPECT_EQ(table->rowCount(), 1);
  popup->close();

  badge(bar, "Ram")->click();
  EXPECT_TRUE(popup->isVisible());
  ASSERT_EQ(table->rowCount(), 1);
  EXPECT_EQ(table->item(0, 1)->text(), QStringLiteral("6.4 GB"));

  // 캔버스 closeRes — 팝업 머리의 ✕(popupClose)를 누르면 닫힌다
  auto* close = popup->findChild<QToolButton*>(QStringLiteral("popupClose"));
  ASSERT_NE(close, nullptr);
  close->click();
  EXPECT_FALSE(popup->isVisible());

  // 항목(items)이 없는 배지는 캔버스처럼 다섯 줄 막대 · 설명만 — 요약 · 표는 숨는다
  bar.setResources(snapshot(ResourceScope::ThisPc, {metric(ResourceKind::Cpu, 10)}));
  badge(bar, "Cpu")->click();
  EXPECT_TRUE(popup->isVisible());
  EXPECT_TRUE(table->isHidden());
  EXPECT_TRUE(popup->findChild<QLabel*>(QStringLiteral("popupTitle"))->isHidden());
  EXPECT_EQ(popup->findChild<QLabel*>(QStringLiteral("popupNoteGpu"))->text(), QStringLiteral("측정할 수 없음"));
  QTest::keyClick(popup, Qt::Key_Escape);  // Esc 로도 닫힌다
  EXPECT_FALSE(popup->isVisible());
}

// NET 은 처리량("312M")을 값으로 — 수준(▲ · ◆)은 percent 로 정한다
TEST_F(ShellTest, BadgeShowsShortValueWhenGiven) {
  AppBar bar;
  ResourceMetric net = metric(ResourceKind::Net, 95);
  net.value = QStringLiteral("950M");
  bar.setResources(snapshot(ResourceScope::ThisPc, {net}));
  EXPECT_EQ(badge(bar, "Net")->text(), QStringLiteral("NET 950M"));
  EXPECT_EQ(badge(bar, "Net")->accessibleName(), QStringLiteral("NET 950M 위험"));
  EXPECT_FALSE(badge(bar, "Net")->icon().isNull());
  badge(bar, "Net")->click();
  EXPECT_EQ(bar.resourcePopup()->findChild<QLabel*>(QStringLiteral("popupValueNet"))->text(), QStringLiteral("950M"));
  bar.resourcePopup()->close();

  // 서버 이름이 오면 팝업 범위 버튼이 "서버 NODE-A"(캔버스), 범위 토글은 그대로 "서버 ⇄"
  bar.setServerName(QStringLiteral("NODE-A"));
  auto* server = bar.findChild<QToolButton*>(QStringLiteral("scopeServer"));
  EXPECT_EQ(server->text(), QStringLiteral("서버 NODE-A"));
  server->click();
  EXPECT_EQ(bar.findChild<QToolButton*>(QStringLiteral("scopeToggle"))->text(), QStringLiteral("서버 ⇄"));
  bar.setServerName({});
  EXPECT_EQ(server->text(), QStringLiteral("서버"));
}

TEST_F(ShellTest, AppBarButtons) {
  AppBar bar;
  QSignalSpy ws(&bar, &AppBar::workspaceRequested);
  QSignalSpy palette(&bar, &AppBar::paletteRequested);
  bar.findChild<QToolButton*>(QStringLiteral("ws_playback"))->click();
  ASSERT_EQ(ws.count(), 1);
  EXPECT_EQ(ws.at(0).at(0).value<Workspace>(), Workspace::Playback);
  bar.setWorkspace(Workspace::Diagnostics);  // 표시만 — 신호 없음
  EXPECT_EQ(ws.count(), 1);
  EXPECT_TRUE(bar.findChild<QToolButton*>(QStringLiteral("ws_diagnostics"))->isChecked());

  bar.findChild<QToolButton*>(QStringLiteral("paletteButton"))->click();
  EXPECT_EQ(palette.count(), 1);

  ASSERT_NE(bar.mainMenu(), nullptr);
  EXPECT_EQ(bar.findChild<QToolButton*>(QStringLiteral("mainMenuButton"))->menu(), bar.mainMenu());

  bar.findChild<QToolButton*>(QStringLiteral("themeToggle"))->click();
  EXPECT_EQ(ThemeManager::instance().theme(), Theme::Light);

  bar.setTitle(QStringLiteral("관제실 1"));
  EXPECT_EQ(bar.findChild<QLabel*>(QStringLiteral("appTitle"))->text(), QStringLiteral("관제실 1"));
}

TEST_F(ShellTest, HelpButtonPopup) {
  HelpButton help(QStringLiteral("분할 프리셋"), QStringLiteral("타일 배치를 고릅니다."), QStringLiteral("Ctrl+1~8 로도 바꿉니다."));
  EXPECT_EQ(help.text(), QStringLiteral("?"));
  help.click();
  QFrame* popup = help.popup();
  ASSERT_NE(popup, nullptr);
  EXPECT_TRUE(popup->isVisible());
  EXPECT_EQ(popup->findChild<QLabel*>(QStringLiteral("helpTitle"))->text(), QStringLiteral("분할 프리셋"));
  EXPECT_EQ(popup->findChild<QLabel*>(QStringLiteral("helpBody"))->text(), QStringLiteral("타일 배치를 고릅니다."));
  // 캔버스 Help(hasDetail): 구분선 아래 "자세히" 머리 + 글을 늘 펼쳐 보인다(누르는 [자세히] 없음)
  auto* detail = popup->findChild<QLabel*>(QStringLiteral("helpDetail"));
  auto* head = popup->findChild<QLabel*>(QStringLiteral("helpDetailHead"));
  ASSERT_NE(detail, nullptr);
  ASSERT_NE(head, nullptr);
  EXPECT_FALSE(detail->isHidden());
  EXPECT_EQ(detail->text(), QStringLiteral("Ctrl+1~8 로도 바꿉니다."));
  EXPECT_EQ(head->text(), QStringLiteral("자세히"));
  EXPECT_EQ(head->font().pixelSize(), 11);
  EXPECT_EQ(head->font().weight(), QFont::DemiBold);
  EXPECT_DOUBLE_EQ(detail->font().pointSizeF(), 12 * 72.0 / 96.0);
  EXPECT_EQ(popup->findChild<QToolButton*>(QStringLiteral("helpMore")), nullptr);

  QTest::keyClick(popup, Qt::Key_Escape);  // Esc 로 닫힘
  EXPECT_FALSE(popup->isVisible());
  EXPECT_FALSE(help.property("open").toBool());

  // 캔버스 Help.toggle — 열린 채로 ? 를 다시 누르면 닫히고, 또 누르면 다시 열린다
  help.click();
  ASSERT_TRUE(help.popup()->isVisible());
  EXPECT_TRUE(help.property("open").toBool());
  help.click();
  EXPECT_FALSE(help.popup()->isVisible());
  EXPECT_FALSE(help.property("open").toBool());
  help.click();
  EXPECT_TRUE(help.popup()->isVisible());
  help.popup()->close();

  HelpButton plain(QStringLiteral("제목"), QStringLiteral("안내"));
  plain.click();
  ASSERT_NE(plain.popup(), nullptr);
  EXPECT_EQ(plain.popup()->findChild<QWidget*>(QStringLiteral("helpDetailBox")), nullptr);  // detail 없음 = 자세히 칸 없음
  plain.popup()->close();
}

TEST_F(ShellTest, MainWindowWorkspacesAndDocks) {
  MainWindow w;
  EXPECT_EQ(w.menuWidget(), w.appBar());
  EXPECT_EQ(w.leftDock()->objectName(), QStringLiteral("dockLeft"));
  EXPECT_EQ(w.leftDock()->windowTitle(), QStringLiteral("카메라"));
  EXPECT_EQ(w.rightDock()->objectName(), QStringLiteral("dockRight"));
  EXPECT_EQ(w.dockWidgetArea(w.leftDock()), Qt::LeftDockWidgetArea);
  EXPECT_EQ(w.dockWidgetArea(w.rightDock()), Qt::RightDockWidgetArea);

  auto* stack = w.findChild<QStackedWidget*>(QStringLiteral("workspaceStack"));
  ASSERT_NE(stack, nullptr);
  EXPECT_EQ(w.workspace(), Workspace::Live);
  auto* placeholder = qobject_cast<QLabel*>(stack->currentWidget());
  ASSERT_NE(placeholder, nullptr);
  EXPECT_TRUE(placeholder->text().contains(QStringLiteral("준비 중")));

  QSignalSpy spy(&w, &MainWindow::workspaceChanged);
  w.appBar()->findChild<QToolButton*>(QStringLiteral("ws_events"))->click();  // AppBar 요청 → setWorkspace
  EXPECT_EQ(w.workspace(), Workspace::Events);
  ASSERT_EQ(spy.count(), 1);
  EXPECT_EQ(spy.at(0).at(0).value<Workspace>(), Workspace::Events);
  EXPECT_TRUE(qobject_cast<QLabel*>(stack->currentWidget())->text().contains(workspaceName(Workspace::Events)));

  auto* events = new QLabel(QStringLiteral("이벤트 화면"));
  w.setWorkspaceWidget(Workspace::Events, events);
  EXPECT_EQ(stack->currentWidget(), events);
  auto* live = new QLabel(QStringLiteral("라이브 화면"));
  w.setWorkspaceWidget(Workspace::Live, live);
  EXPECT_EQ(stack->currentWidget(), events);
  w.setWorkspace(Workspace::Events);  // 같은 작업 공간 — 신호 없음
  EXPECT_EQ(spy.count(), 1);

  w.setWorkspace(Workspace::Live);
  EXPECT_EQ(stack->currentWidget(), live);
  EXPECT_EQ(spy.count(), 2);
  EXPECT_TRUE(w.appBar()->findChild<QToolButton*>(QStringLiteral("ws_live"))->isChecked());

  w.showNotice(QStringLiteral("자동 저장됨"));
  EXPECT_EQ(w.statusBar()->currentMessage(), QStringLiteral("자동 저장됨"));
  auto* status = new QLabel(QStringLiteral("노드 A"));
  w.addStatusWidget(status);
  EXPECT_TRUE(w.statusBar()->isAncestorOf(status));
}
