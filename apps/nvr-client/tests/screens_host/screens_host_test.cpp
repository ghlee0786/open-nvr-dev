// 화면 기반(ScreenHost · MainWindow 자리) 시험 — 의도 등록 · invoke · 설정 페이지 지연 생성 · 메뉴 항목 · 별도 창 · 도크 · 하단 패널
#include <QAction>
#include <QDockWidget>
#include <QLabel>
#include <QListWidget>
#include <QElapsedTimer>
#include <QMessageBox>
#include <QTimer>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QStatusBar>
#include <gtest/gtest.h>

#include <QPointer>
#include <QTest>
#include <nlohmann/json.hpp>

#include "actions/action_registry.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using screens::ScreenHost;

namespace {

class ScreenHostTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  }

  ui::MainWindow window;
  actions::ActionRegistry registry;
  ScreenHost host{&window, &registry};
};

// 부를 때마다 수를 세는 페이지 공장
ScreenHost::Factory counting(int& count, const QString& name) {
  return [&count, name] {
    ++count;
    auto* w = new QLabel(name);
    w->setObjectName(name);
    return w;
  };
}

}  // namespace

TEST_F(ScreenHostTest, IntentRegisterAndInvoke) {
  QVariantMap got;
  int calls = 0;
  EXPECT_FALSE(host.hasIntent(QStringLiteral("playback.open")));
  host.registerIntent(QStringLiteral("playback.open"), [&](const QVariantMap& args) {
    ++calls;
    got = args;
  });
  EXPECT_TRUE(host.hasIntent(QStringLiteral("playback.open")));
  EXPECT_TRUE(host.hasIntent(QStringLiteral("settings.open")));  // 기반이 처리한다

  const qint64 at = 1'761'230'000'000'000;
  host.invoke(QStringLiteral("playback.open"),
              {{QStringLiteral("cameras"), QStringList{QStringLiteral("cam1"), QStringLiteral("cam2")}},
               {QStringLiteral("at_us"), at}});
  ASSERT_EQ(calls, 1);
  EXPECT_EQ(got.value(QStringLiteral("cameras")).toStringList(), (QStringList{QStringLiteral("cam1"), QStringLiteral("cam2")}));
  EXPECT_EQ(got.value(QStringLiteral("at_us")).toLongLong(), at);

  // 다시 등록하면 바뀐다
  int second = 0;
  host.registerIntent(QStringLiteral("playback.open"), [&](const QVariantMap&) { ++second; });
  host.invoke(QStringLiteral("playback.open"));
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(second, 1);

  // 모르는 의도 = "준비 중"
  host.invoke(QStringLiteral("export.open"), {{QStringLiteral("cameras"), QStringList{QStringLiteral("cam1")}}});
  EXPECT_EQ(window.statusBar()->currentMessage(), QStringLiteral("준비 중"));
}

TEST_F(ScreenHostTest, SettingsPagesAreCreatedOnFirstOpen) {
  int camera = 0, roles = 0, storage = 0;
  auto* stack = window.findChild<QStackedWidget*>(QStringLiteral("workspaceStack"));
  ASSERT_NE(stack, nullptr);
  // 페이지가 없으면 설정도 '준비 중'
  EXPECT_NE(stack->widget(3)->objectName(), QStringLiteral("settingsWorkspace"));

  host.addSettingsPage(QStringLiteral("camera"), QStringLiteral("카메라"), QStringLiteral("장치"), counting(camera, QStringLiteral("S10")));
  host.addSettingsPage(QStringLiteral("roles"), QStringLiteral("역할 · 권한"), QStringLiteral("보안"), counting(roles, QStringLiteral("S12")));
  host.addSettingsPage(QStringLiteral("storage"), QStringLiteral("저장소"), QStringLiteral("장치"), counting(storage, QStringLiteral("S13")));
  EXPECT_EQ(camera + roles + storage, 0);  // 등록만으로는 만들지 않는다
  // 묶음의 첫 등록 순서 → 그 안의 등록 순서
  EXPECT_EQ(window.settingsPageIds(), (QStringList{QStringLiteral("camera"), QStringLiteral("storage"), QStringLiteral("roles")}));

  auto* nav = window.findChild<QListWidget*>(QStringLiteral("settingsNav"));
  ASSERT_NE(nav, nullptr);
  QStringList rows;
  for (int i = 0; i < nav->count(); ++i) rows << nav->item(i)->text();
  EXPECT_EQ(rows, (QStringList{QStringLiteral("장치"), QStringLiteral("카메라"), QStringLiteral("저장소"),
                               QStringLiteral("보안"), QStringLiteral("역할 · 권한")}));
  EXPECT_EQ(nav->item(0)->flags(), Qt::NoItemFlags);  // 묶음 머리는 고를 수 없다

  // settings.open {page} → 설정 작업 공간 + 그 페이지만 만든다
  QSignalSpy opened(&window, &ui::MainWindow::settingsPageOpened);
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("roles")}});
  EXPECT_EQ(window.workspace(), Workspace::Settings);
  EXPECT_EQ(stack->currentWidget()->objectName(), QStringLiteral("settingsWorkspace"));
  EXPECT_EQ(roles, 1);
  EXPECT_EQ(camera + storage, 0);
  auto* pages = window.findChild<QStackedWidget*>(QStringLiteral("settingsStack"));
  ASSERT_NE(pages, nullptr);
  EXPECT_EQ(pages->currentWidget()->objectName(), QStringLiteral("S12"));
  EXPECT_EQ(window.currentSettingsPage(), QStringLiteral("roles"));
  EXPECT_EQ(nav->currentItem()->text(), QStringLiteral("역할 · 권한"));
  ASSERT_EQ(opened.count(), 1);
  EXPECT_EQ(opened.at(0).at(0).toString(), QStringLiteral("roles"));

  // 다시 열어도 새로 만들지 않는다 · 작업 공간을 오가도 그 페이지가 남는다
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("roles")}});
  window.setWorkspace(Workspace::Live);
  window.setWorkspace(Workspace::Settings);
  EXPECT_EQ(roles, 1);
  EXPECT_EQ(window.currentSettingsPage(), QStringLiteral("roles"));

  // 왼쪽 목록에서 고르면 그 페이지를 연다
  nav->setCurrentRow(2);  // 저장소
  EXPECT_EQ(storage, 1);
  EXPECT_EQ(pages->currentWidget()->objectName(), QStringLiteral("S13"));
  EXPECT_EQ(window.settingsPage(QStringLiteral("camera")), nullptr);

  // 모르는 페이지 = "준비 중"(지금 페이지는 그대로)
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("cluster")}});
  EXPECT_EQ(window.statusBar()->currentMessage(), QStringLiteral("준비 중"));
  EXPECT_EQ(window.currentSettingsPage(), QStringLiteral("storage"));
}

// U-046 시연 결함 1: UIA SelectionItem(화면 읽기 · 자동화)은 현재 항목을 바꾸지 않고 선택만 바꾼다 — 그때도 그 페이지를 연다
// (전에는 currentItemChanged 에만 열어 목록 선택은 바뀌는데 오른쪽은 앞 페이지 그대로였다)
TEST_F(ScreenHostTest, SelectingSettingsItemWithoutCurrentChangeOpensPage) {
  int camera = 0, storage = 0;
  host.addSettingsPage(QStringLiteral("camera"), QStringLiteral("카메라"), QStringLiteral("장치"), counting(camera, QStringLiteral("S10")));
  host.addSettingsPage(QStringLiteral("storage"), QStringLiteral("저장소"), QStringLiteral("장치"), counting(storage, QStringLiteral("S13")));
  host.invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("camera")}});
  auto* nav = window.findChild<QListWidget*>(QStringLiteral("settingsNav"));
  auto* pages = window.findChild<QStackedWidget*>(QStringLiteral("settingsStack"));
  ASSERT_NE(nav, nullptr);
  ASSERT_NE(pages, nullptr);
  ASSERT_EQ(nav->item(2)->text(), QStringLiteral("저장소"));
  nav->selectionModel()->select(nav->model()->index(2, 0), QItemSelectionModel::ClearAndSelect);  // 현재 항목은 그대로
  EXPECT_EQ(storage, 1);
  EXPECT_EQ(pages->currentWidget()->objectName(), QStringLiteral("S13"));
  EXPECT_EQ(window.currentSettingsPage(), QStringLiteral("storage"));
  EXPECT_EQ(camera, 1);
}

TEST_F(ScreenHostTest, SettingsWorkspaceOpensFirstPage) {
  int first = 0, second = 0;
  host.addSettingsPage(QStringLiteral("privacy"), QStringLiteral("개인정보"), QStringLiteral("보안"), counting(first, QStringLiteral("S22")));
  host.addSettingsPage(QStringLiteral("audit"), QStringLiteral("감사"), QStringLiteral("보안"), counting(second, QStringLiteral("S20")));
  window.setWorkspace(Workspace::Settings);  // 작업 공간 단추로 처음 열면 첫 페이지
  EXPECT_EQ(first, 1);
  EXPECT_EQ(second, 0);
  EXPECT_EQ(window.currentSettingsPage(), QStringLiteral("privacy"));
}

TEST_F(ScreenHostTest, MenuActionsAndToolWindows) {
  QSignalSpy changed(&host, &ScreenHost::menuChanged);
  EXPECT_EQ(ScreenHost::menuNames(), (QStringList{QStringLiteral("파일"), QStringLiteral("보기"), QStringLiteral("카메라"),
                                                  QStringLiteral("재생"), QStringLiteral("이벤트"), QStringLiteral("도구"),
                                                  QStringLiteral("관리"), QStringLiteral("창"), QStringLiteral("도움말")}));
  registry.add({QStringLiteral("export.open"), QStringLiteral("내보내기…"), {}, actions::Scope::Global});
  host.addMenuAction(QStringLiteral("파일"), QStringLiteral("export.open"));
  host.addMenuAction(QStringLiteral("파일"), QStringLiteral("export.open"));  // 두 번 넣지 않는다
  host.addMenuAction(QStringLiteral("도구"), QStringLiteral("app.palette"));
  EXPECT_EQ(host.menuActions(QStringLiteral("파일")), QStringList{QStringLiteral("export.open")});
  EXPECT_EQ(host.menuActions(QStringLiteral("도구")), QStringList{QStringLiteral("app.palette")});
  EXPECT_TRUE(host.menuActions(QStringLiteral("관리")).isEmpty());
  EXPECT_EQ(changed.count(), 2);

  // 별도 창: 동작 등록 + "창" 메뉴, 처음 열 때 한 번 만든다
  int made = 0;
  host.addToolWindow(QStringLiteral("S16"), QStringLiteral("알람 콘솔"), counting(made, QStringLiteral("S16-content")));
  const QString id = ScreenHost::toolWindowActionId(QStringLiteral("S16"));
  QAction* a = registry.action(id);
  ASSERT_NE(a, nullptr);
  EXPECT_EQ(a->text(), QStringLiteral("알람 콘솔"));
  EXPECT_TRUE(window.actions().contains(a));
  EXPECT_EQ(host.menuActions(QStringLiteral("창")), QStringList{id});
  EXPECT_EQ(made, 0);
  EXPECT_EQ(window.toolWindow(QStringLiteral("S16")), nullptr);
  a->trigger();
  QWidget* tool = window.toolWindow(QStringLiteral("S16"));
  ASSERT_NE(tool, nullptr);
  EXPECT_TRUE(tool->isVisible());
  EXPECT_TRUE(tool->isWindow());
  EXPECT_EQ(tool->objectName(), QStringLiteral("S16"));
  EXPECT_NE(tool->findChild<QLabel*>(QStringLiteral("S16-content")), nullptr);
  tool->close();  // 닫으면 숨기만
  a->trigger();
  EXPECT_EQ(made, 1);
  EXPECT_EQ(window.toolWindow(QStringLiteral("S16")), tool);
  EXPECT_TRUE(tool->isVisible());
  tool->close();
}

TEST_F(ScreenHostTest, DocksBottomPanelAndPages) {
  auto* tree = new QLabel(QStringLiteral("트리"));
  QDockWidget* dock = host.addLeftDock(QStringLiteral("S1-02"), QStringLiteral("카메라"), tree);
  ASSERT_NE(dock, nullptr);
  EXPECT_EQ(dock->objectName(), QStringLiteral("S1-02"));
  EXPECT_EQ(dock->widget(), tree);
  EXPECT_EQ(window.dockWidgetArea(dock), Qt::LeftDockWidgetArea);
  EXPECT_TRUE(window.leftDock()->isHidden());  // 빈 기본 도크는 숨는다
  QDockWidget* events = host.addRightDock(QStringLiteral("S1-14"), QStringLiteral("이벤트"), new QLabel);
  EXPECT_EQ(window.dockWidgetArea(events), Qt::RightDockWidgetArea);
  EXPECT_TRUE(window.rightDock()->isHidden());

  auto* timeline = new QLabel(QStringLiteral("타임라인"));
  host.addBottomPanel(Workspace::Playback, timeline);
  auto* bottom = window.findChild<QStackedWidget*>(QStringLiteral("bottomPanel"));
  ASSERT_NE(bottom, nullptr);
  EXPECT_TRUE(bottom->isHidden());  // 라이브에는 하단 패널이 없다
  window.setWorkspace(Workspace::Playback);
  EXPECT_FALSE(bottom->isHidden());
  EXPECT_EQ(bottom->currentWidget(), timeline);
  window.setWorkspace(Workspace::Events);
  EXPECT_TRUE(bottom->isHidden());

  auto* page = new QLabel(QStringLiteral("이벤트 검색"));
  host.setWorkspacePage(Workspace::Events, page);
  EXPECT_EQ(window.findChild<QStackedWidget*>(QStringLiteral("workspaceStack"))->currentWidget(), page);
  EXPECT_EQ(host.overlayParent(), &window);
}

// spare 16(보안, 공용): 설정 페이지 · 도구 창은 처음 열 때 한 번 만들어져 앞 사용자의 데이터를 들고 있다 — 로그아웃하면
// 만든 것을 모두 버리고(목록 · 메뉴 자리는 그대로), 다음에 열 때 공장으로 새로 만든다. 화면마다 고치지 않고 한 곳(로그인 모듈)에서.
TEST(ScreensHostLogout, DropsEverySettingsPageAndToolWindow) {
  using nlohmann::json;
  using Response = test::FakeHttpServer::Response;
  test::tempDataDir();
  test::FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  http.route("POST", "/api/v1/auth/login", [&](const auto&) {
    return Response::json(200, {{"token", "tok"},
                                {"user", {{"id", "u1"}, {"username", "kim"}}},
                                {"permissions", json::array({"system.config"})},
                                {"cluster", {{"nodes", json::array({{{"id", "A"},
                                                                     {"url", http.url().toString().toStdString()},
                                                                     {"media", "tls://127.0.0.1:1"},
                                                                     {"role", "active"}}})}}}});
  });
  http.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installLogin(ctx);
  int made = 0;
  const auto factory = [&made] { return [&made]() -> QWidget* { ++made; return new QLabel(QStringLiteral("앞 사용자 데이터")); }; };
  host.addSettingsPage(QStringLiteral("one"), QStringLiteral("하나"), QStringLiteral("시스템"), factory());
  host.addSettingsPage(QStringLiteral("two"), QStringLiteral("둘"), QStringLiteral("보안"), factory());
  host.addToolWindow(QStringLiteral("tool"), QStringLiteral("도구"), factory());

  session.login({http.url().toString()}, QStringLiteral("kim"), QStringLiteral("pw"));
  ASSERT_TRUE(test::waitFor([&] { return session.state() == net::SessionManager::State::Online; }));
  ASSERT_TRUE(window.openSettingsPage(QStringLiteral("one")));
  ASSERT_TRUE(window.openSettingsPage(QStringLiteral("two")));
  ASSERT_NE(window.openToolWindow(QStringLiteral("tool")), nullptr);
  QPointer<QWidget> one = window.settingsPage(QStringLiteral("one")), two = window.settingsPage(QStringLiteral("two")),
                    tool = window.toolWindow(QStringLiteral("tool"));
  ASSERT_TRUE(one && two && tool);
  EXPECT_EQ(made, 3);

  session.logout();
  EXPECT_EQ(window.settingsPage(QStringLiteral("one")), nullptr);
  EXPECT_EQ(window.settingsPage(QStringLiteral("two")), nullptr);
  EXPECT_EQ(window.toolWindow(QStringLiteral("tool")), nullptr);
  QTest::qWait(50);
  EXPECT_TRUE(one.isNull() && two.isNull() && tool.isNull());  // 만든 위젯은 지워졌다
  EXPECT_EQ(window.settingsPageIds(), (QStringList{QStringLiteral("one"), QStringLiteral("two")}));  // 자리는 그대로
  EXPECT_TRUE(host.menuActions(QStringLiteral("관리")).contains(ScreenHost::settingsPageActionId(QStringLiteral("one"))));

  // 다음에 열면 새로 만든다
  ASSERT_TRUE(window.openSettingsPage(QStringLiteral("one")));
  ASSERT_NE(window.openToolWindow(QStringLiteral("tool")), nullptr);
  EXPECT_EQ(made, 5);
  window.toolWindow(QStringLiteral("tool"))->close();
}

// 리뷰 d543 F1: 페이지가 자기를 부모로 띄운 모달이 열린 채 로그아웃되면, 모달 고리 안에서 페이지를 지우지 않는다 —
// 모달은 닫히고 exec 에서 돌아온 슬롯은 아직 살아 있는(숨겨지고 꺼진) 페이지에서 끝나며, 페이지는 그 뒤에 지워진다.
TEST(ScreensHostLogout, ModalOpenDuringLogoutClosesThenDropsLater) {
  using nlohmann::json;
  using Response = test::FakeHttpServer::Response;
  test::tempDataDir();
  test::FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  http.route("POST", "/api/v1/auth/login", [&](const auto&) {
    return Response::json(200, {{"token", "tok"},
                                {"user", {{"id", "u1"}, {"username", "kim"}}},
                                {"permissions", json::array({"system.config"})},
                                {"cluster", {{"nodes", json::array({{{"id", "A"},
                                                                     {"url", http.url().toString().toStdString()},
                                                                     {"media", "tls://127.0.0.1:1"},
                                                                     {"role", "active"}}})}}}});
  });
  http.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installLogin(ctx);
  host.addSettingsPage(QStringLiteral("one"), QStringLiteral("하나"), QStringLiteral("시스템"),
                       [] { return new QLabel(QStringLiteral("앞 사용자 데이터")); });
  session.login({http.url().toString()}, QStringLiteral("kim"), QStringLiteral("pw"));
  ASSERT_TRUE(test::waitFor([&] { return session.state() == net::SessionManager::State::Online; }));
  ASSERT_TRUE(window.openSettingsPage(QStringLiteral("one")));
  QPointer<QWidget> page = window.settingsPage(QStringLiteral("one"));
  ASSERT_TRUE(page);

  // 페이지가 띄운 모달(QMessageBox) 안에서 로그아웃(세션 만료 · 잠금 화면 로그아웃을 흉내)
  // Escape 단추가 없는 꼴(예 · 아니요) — close() 로는 닫히지 않는다(리뷰 d543 MINOR)
  auto* box = new QMessageBox(QMessageBox::Question, QStringLiteral("확인"), QStringLiteral("모달"), QMessageBox::Yes | QMessageBox::No, page);
  QTimer::singleShot(50, &session, [&] { session.logout(); });
  QTimer::singleShot(5000, box, [box] { box->done(QMessageBox::Ok); });  // 안전판 — 고침이 닫지 못하면 시험이 멈추지 않게
  QElapsedTimer clock;
  clock.start();
  box->exec();
  EXPECT_LT(clock.elapsed(), 4000);  // 로그아웃이 모달을 닫았다(안전판 5초 전에)
  // exec 에서 돌아온 이 자리(페이지의 슬롯 자리)에서 페이지는 아직 살아 있어야 한다 — 숨겨지고 꺼진 채
  ASSERT_FALSE(page.isNull());
  EXPECT_TRUE(page->isHidden());
  EXPECT_FALSE(page->isEnabled());
  EXPECT_EQ(window.settingsPage(QStringLiteral("one")), nullptr);
  // 고리가 풀린 뒤에 지워진다
  EXPECT_TRUE(test::waitFor([&] { return page.isNull(); }));
}
