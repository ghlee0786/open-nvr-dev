// 단축키(S15) 화면 시험 — 범위별 목록 · 검색 · 범위 칩 · 키 바꾸기(키 누름) · 충돌 표시 · 덮어쓰기 확인 · 행/편집 줄 기본값
// · 전체 되돌리기 2차 확인 · 충돌 띠 · 도움말 덮개(F1) · 설치(설정 페이지 · palette.open 의도 · 팔레트 화면 결과)를 본다.
#include <memory>

#include <QAction>
#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QTreeWidget>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "actions/command_palette.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "screens/shortcuts/shortcut_help.h"
#include "screens/shortcuts/shortcuts_page.h"
#include "support/qt_test_util.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::shortcuts;
using nvr::client::actions::ActionRegistry;
using nvr::client::actions::Scope;
using nvr::client::test::waitUntil;

namespace {

constexpr int kWaitMs = 10000;

QKeySequence k(const char* portable) { return QKeySequence::fromString(QLatin1StringView(portable)); }

template <typename T>
T* find(QWidget* root, const QString& name) {
  T* w = root->findChild<T*>(name);
  EXPECT_NE(w, nullptr) << name.toStdString();
  return w;
}

class ShortcutsPageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    actions::registerDefaults(reg);
    page = std::make_unique<ShortcutsPage>(ShortcutsPage::Deps{&reg, nullptr});
    page->resize(1200, 800);
    page->show();
  }
  QTreeWidget* table() { return find<QTreeWidget>(page.get(), QStringLiteral("S15-02")); }
  QPushButton* keycap(const QString& id) { return page->findChild<QPushButton*>(QStringLiteral("S15-02-key-") + id); }
  QWidget* capture() { return find<QWidget>(page.get(), QStringLiteral("S15-02-capture")); }
  QPushButton* button(const QString& name) { return find<QPushButton>(page.get(), name); }
  QLabel* label(const QString& name) { return find<QLabel>(page.get(), name); }
  // 표 안 버튼의 클릭은 다음 이벤트 때 처리된다(QueuedConnection)
  void clickKey(const QString& id) {
    QPushButton* cap = keycap(id);
    ASSERT_NE(cap, nullptr) << id.toStdString();
    cap->click();
    ASSERT_TRUE(waitUntil([&] { return page->editing() == id; }, kWaitMs));
  }
  QStringList groups() {
    QStringList out;
    for (int i = 0; i < table()->topLevelItemCount(); ++i) out << table()->topLevelItem(i)->text(0);
    return out;
  }
  int rowCount() {
    int n = 0;
    for (int i = 0; i < table()->topLevelItemCount(); ++i) n += table()->topLevelItem(i)->childCount();
    return n;
  }

  ActionRegistry reg;
  std::unique_ptr<ShortcutsPage> page;
};

}  // namespace

TEST_F(ShortcutsPageTest, GroupedByScopeWithSearchAndScopeChips) {
  EXPECT_EQ(page->objectName(), "S15");
  EXPECT_EQ(groups(), (QStringList{"전역 · 11", "그리드 · 34", "라이브 · 5", "재생 · 19", "PTZ · 15", "알람 · 2"}));
  EXPECT_EQ(rowCount(), 86);
  EXPECT_EQ(label("S15-02-count")->text(), "동작 86 · 바꾼 키 0");
  EXPECT_EQ(keycap("app.fullscreen")->text(), "F11");
  EXPECT_EQ(keycap("alarm.ack")->text(), "—");
  EXPECT_EQ(keycap("app.fullscreen")->property("keycap").toString(), "normal");
  EXPECT_EQ(label("S15-03-summary")->text(), "✓ 충돌 없음");
  EXPECT_FALSE(button("S15-03-reset")->isEnabled());  // 바꾼 키가 없다

  // 검색 — 이름(초성 포함) · id · 키
  auto* search = find<QLineEdit>(page.get(), QStringLiteral("S15-02-search"));
  search->setText("전체 화면");
  EXPECT_EQ(groups(), QStringList{"전역 · 1"});
  search->setText("ㅅㄴㅅ");  // 스냅샷 · 스냅샷 패널
  EXPECT_EQ(groups(), (QStringList{"라이브 · 1", "재생 · 1"}));
  search->setText("playback.export");
  EXPECT_EQ(groups(), QStringList{"재생 · 1"});
  search->setText("없는 동작 qqq");
  EXPECT_FALSE(table()->isVisibleTo(page.get()));
  EXPECT_TRUE(label("S15-02-empty")->isVisibleTo(page.get()));
  search->clear();
  EXPECT_TRUE(table()->isVisibleTo(page.get()));

  // 범위 칩
  button("S15-02-scope-playback")->click();
  EXPECT_EQ(groups(), QStringList{"재생 · 19"});
  search->setText("이벤트");
  EXPECT_EQ(groups(), QStringList{"재생 · 2"});
  search->clear();
  button("S15-02-scope-all")->click();
  EXPECT_EQ(groups().size(), 6);
}

TEST_F(ShortcutsPageTest, ChangeKeyByPressing) {
  QSignalSpy changed(&reg, &ActionRegistry::keysChanged);
  QSignalSpy notice(page.get(), &ShortcutsPage::notice);
  clickKey("app.fullscreen");
  auto* edit = find<QWidget>(page.get(), QStringLiteral("S15-02-edit"));
  EXPECT_TRUE(edit->isVisibleTo(page.get()));
  EXPECT_TRUE(label("S15-02-editTitle")->text().startsWith("전역 · 전체 화면"));
  EXPECT_EQ(keycap("app.fullscreen")->property("keycap").toString(), "editing");
  EXPECT_FALSE(button("S15-02-default")->isEnabled());  // 아직 기본값

  // 수식키만 누르면 아무 일도 없다
  QTest::keyClick(capture(), Qt::Key_Control, Qt::ControlModifier);
  EXPECT_EQ(changed.size(), 0);
  QTest::keyClick(capture(), Qt::Key_F11, Qt::ControlModifier);
  EXPECT_EQ(changed.size(), 1);
  EXPECT_EQ(reg.key("app.fullscreen"), k("Ctrl+F11"));
  EXPECT_TRUE(page->editing().isEmpty());
  EXPECT_FALSE(edit->isVisibleTo(page.get()));
  EXPECT_EQ(notice.size(), 1);
  EXPECT_TRUE(keycap("app.fullscreen")->text().startsWith(k("Ctrl+F11").toString(QKeySequence::NativeText)));
  EXPECT_EQ(keycap("app.fullscreen")->property("keycap").toString(), "changed");
  EXPECT_EQ(label("S15-02-count")->text(), "동작 86 · 바꾼 키 1");
  EXPECT_TRUE(button("S15-03-reset")->isEnabled());

  // Esc = 취소(키는 그대로)
  clickKey("tab.rename");
  QTest::keyClick(capture(), Qt::Key_Escape);
  EXPECT_TRUE(page->editing().isEmpty());
  EXPECT_EQ(reg.key("tab.rename"), k("F2"));

  // 키 없음
  clickKey("tab.rename");
  button("S15-02-clear")->click();
  EXPECT_TRUE(reg.key("tab.rename").isEmpty());
  EXPECT_EQ(keycap("tab.rename")->text(), "— · 바뀜");

  // 행의 [기본값] — 되돌린다
  QPushButton* back = page->findChild<QPushButton*>("S15-02-reset-tab.rename");
  ASSERT_NE(back, nullptr);
  back->click();
  ASSERT_TRUE(waitUntil([&] { return reg.key("tab.rename") == k("F2"); }, kWaitMs));
  EXPECT_EQ(page->findChild<QPushButton*>("S15-02-reset-tab.rename"), nullptr);
}

TEST_F(ShortcutsPageTest, ConflictShownThenOverwriteConfirms) {
  clickKey("tab.rename");  // 그리드
  // Ctrl+K = 전역 명령 팔레트 — 바로 바꾸지 않고 상대를 보인다
  QTest::keyClick(capture(), Qt::Key_K, Qt::ControlModifier);
  EXPECT_EQ(reg.key("tab.rename"), k("F2"));
  EXPECT_EQ(page->editing(), "tab.rename");
  EXPECT_TRUE(label("S15-02-conflict")->isVisibleTo(page.get()));
  EXPECT_TRUE(label("S15-02-conflict")->text().contains("전역 · 명령 팔레트"));
  EXPECT_TRUE(button("S15-02-overwrite")->isVisibleTo(page.get()));

  // 다른 키를 누르면 충돌 없이 바뀐다 — 덮어쓰기는 사라진다
  QTest::keyClick(capture(), Qt::Key_F4, Qt::ShiftModifier);
  EXPECT_EQ(reg.key("tab.rename"), k("Shift+F4"));
  EXPECT_TRUE(page->editing().isEmpty());

  // 다시 충돌 → [덮어쓰기]
  clickKey("tab.rename");
  QTest::keyClick(capture(), Qt::Key_K, Qt::ControlModifier);
  QSignalSpy changed(&reg, &ActionRegistry::keysChanged);
  button("S15-02-overwrite")->click();
  EXPECT_EQ(changed.size(), 1);
  EXPECT_EQ(reg.key("tab.rename"), k("Ctrl+K"));
  EXPECT_TRUE(reg.key("app.palette").isEmpty());
  EXPECT_TRUE(page->editing().isEmpty());
  EXPECT_EQ(keycap("app.palette")->text(), "— · 바뀜");

  // 팔레트의 [기본값으로] — 기본 키(Ctrl+K)를 tab.rename 이 쓰고 있으므로 충돌을 보이고 다시 덮어쓰기를 묻는다
  clickKey("app.palette");
  EXPECT_TRUE(button("S15-02-default")->isEnabled());
  button("S15-02-default")->click();
  EXPECT_TRUE(reg.key("app.palette").isEmpty());
  EXPECT_TRUE(label("S15-02-conflict")->isVisibleTo(page.get()));
  EXPECT_TRUE(label("S15-02-conflict")->text().contains("그리드 · 탭 이름 바꾸기"));
  button("S15-02-overwrite")->click();
  EXPECT_EQ(reg.key("app.palette"), k("Ctrl+K"));
  EXPECT_FALSE(reg.isCustomized("app.palette"));
  EXPECT_TRUE(reg.key("tab.rename").isEmpty());
}

TEST_F(ShortcutsPageTest, ResetAllNeedsSecondConfirm) {
  ASSERT_TRUE(reg.setUserKey("app.fullscreen", k("Ctrl+F11")));
  ASSERT_TRUE(reg.setUserKey("live.snapshot", k("Shift+S")));
  auto* ask = find<QWidget>(page.get(), QStringLiteral("S15-03-resetAsk"));
  EXPECT_FALSE(ask->isVisibleTo(page.get()));
  button("S15-03-reset")->click();
  EXPECT_TRUE(ask->isVisibleTo(page.get()));
  EXPECT_TRUE(ask->findChild<QLabel*>()->text().contains("바꾼 키 2개"));
  // 취소하면 그대로
  button("S15-03-resetCancel")->click();
  EXPECT_FALSE(ask->isVisibleTo(page.get()));
  EXPECT_EQ(reg.key("app.fullscreen"), k("Ctrl+F11"));
  // 확인하면 모두 기본값
  button("S15-03-reset")->click();
  button("S15-03-resetConfirm")->click();
  EXPECT_EQ(reg.key("app.fullscreen"), k("F11"));
  EXPECT_EQ(reg.key("live.snapshot"), k("S"));
  EXPECT_TRUE(reg.userOverrides().empty());
  EXPECT_FALSE(ask->isVisibleTo(page.get()));
  EXPECT_FALSE(button("S15-03-reset")->isEnabled());
}

TEST_F(ShortcutsPageTest, ConflictBandListsPairsAndFixOpensEdit) {
  // 다른 화면이 전역 동작을 기본 키 충돌로 등록한 경우(add 는 충돌을 막지 않는다)
  reg.add({"test.global", "시험 전역", k("Ctrl+T"), Scope::Global});
  emit reg.keysChanged();
  auto* band = find<QWidget>(page.get(), QStringLiteral("S15-03"));
  EXPECT_EQ(band->property("conflict").toBool(), true);
  EXPECT_EQ(label("S15-03-summary")->text(), "⚠ 충돌 1건 — 둘 중 하나의 키를 바꾸세요");
  EXPECT_EQ(keycap("tab.new")->property("keycap").toString(), "conflict");
  EXPECT_EQ(keycap("test.global")->property("keycap").toString(), "conflict");
  QPushButton* fix = page->findChild<QPushButton*>("S15-03-fix-0");
  ASSERT_NE(fix, nullptr);
  fix->click();
  ASSERT_TRUE(waitUntil([&] { return page->editing() == "test.global"; }, kWaitMs));
  QTest::keyClick(capture(), Qt::Key_T, Qt::ControlModifier | Qt::AltModifier);
  EXPECT_TRUE(reg.conflicts().isEmpty());
  ASSERT_TRUE(waitUntil([&] { return label("S15-03-summary") && label("S15-03-summary")->text() == "✓ 충돌 없음"; }, kWaitMs));
}

TEST_F(ShortcutsPageTest, CaptureTakesTabAndGlobalKeysBeforeShortcuts) {
  // 전역 단축키(ApplicationShortcut)로 창에 붙어 있어도 받는 칸이 먼저 받는다(ShortcutOverride 수락)
  QMainWindow window;
  window.addAction(reg.action("app.palette"));
  window.show();
  QSignalSpy palette(reg.action("app.palette"), &QAction::triggered);
  page->activateWindow();
  clickKey("live.zoom");
  ASSERT_TRUE(waitUntil([&] { return QApplication::focusWidget() == capture(); }, kWaitMs));
  QTest::keyClick(capture(), Qt::Key_K, Qt::ControlModifier);
  EXPECT_EQ(palette.size(), 0);
  EXPECT_TRUE(label("S15-02-conflict")->text().contains("명령 팔레트"));  // 팔레트가 열리지 않고 충돌로 보인다
  QTest::keyClick(capture(), Qt::Key_Backtab, Qt::ShiftModifier);
  EXPECT_EQ(reg.key("live.zoom"), k("Shift+Tab"));
  EXPECT_EQ(palette.size(), 0);
}

TEST_F(ShortcutsPageTest, HelpButtonRequestsOverlay) {
  QSignalSpy help(page.get(), &ShortcutsPage::helpRequested);
  button("S15-help")->click();
  EXPECT_EQ(help.size(), 1);
  EXPECT_TRUE(button("S15-help")->toolTip().contains("F1"));
}

TEST(ShortcutHelpOverlay, ListsKeysByScopeAndCloses) {
  test::tempDataDir();
  ActionRegistry reg;
  actions::registerDefaults(reg);
  reg.setActiveScopes({Scope::Grid});
  QWidget host;
  host.resize(1280, 800);
  host.show();
  ShortcutHelp help(&reg, &host);
  EXPECT_FALSE(help.isVisible());
  help.toggle();
  EXPECT_TRUE(help.isVisible());
  EXPECT_EQ(help.geometry(), host.rect());
  // 켜진 범위는 그대로, 꺼진 범위는 '지금 쓸 수 없음'
  auto heads = [&] {
    QStringList out;
    for (QLabel* l : help.findChildren<QLabel*>())
      if (l->property("head").toBool() || l->property("off").toBool())
        if (l->font().weight() == QFont::DemiBold) out << l->text();
    return out;
  };
  EXPECT_TRUE(heads().contains("그리드"));
  EXPECT_TRUE(heads().contains("재생 · 지금 쓸 수 없음"));
  bool found = false;
  for (QLabel* l : help.findChildren<QLabel*>())
    if (l->property("kbd").toBool() && l->text() == "F11") found = true;
  EXPECT_TRUE(found);
  // 키 없는 동작(알람)은 늘어놓지 않는다 — 알람 범위는 머리만
  EXPECT_EQ(help.findChild<QWidget*>("shortcutHelp-알람")->findChildren<QLabel*>().size(), 1);

  QTest::keyClick(&help, Qt::Key_Escape);
  EXPECT_FALSE(help.isVisible());
  help.toggle();
  help.toggle();  // F1 을 다시 누르면 닫힌다
  EXPECT_FALSE(help.isVisible());

  QSignalSpy edit(&help, &ShortcutHelp::editRequested);
  help.open();
  help.findChild<QPushButton*>("shortcutHelpEdit")->click();
  EXPECT_EQ(edit.size(), 1);
  EXPECT_FALSE(help.isVisible());
  // 카드 밖을 누르면 닫힌다
  help.open();
  QTest::mouseClick(&help, Qt::LeftButton, {}, QPoint(2, 2));
  EXPECT_FALSE(help.isVisible());
}

TEST(ShortcutsInstall, SettingsPageIntentPaletteAndHelp) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  window.resize(1280, 800);
  window.show();
  ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  // 조립처럼 팔레트를 먼저 만든다(주 창의 자식 · app.palette 에 잇는다)
  auto* palette = new actions::CommandPalette(&registry, &window);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installShortcuts(ctx);

  EXPECT_TRUE(window.settingsPageIds().contains("shortcuts"));
  EXPECT_EQ(window.settingsPage("shortcuts"), nullptr);  // 처음 열 때 만든다

  // palette.open {query}
  ASSERT_TRUE(host.hasIntent("palette.open"));
  host.invoke("palette.open", {{"query", "전체 화면"}});
  EXPECT_TRUE(palette->isVisible());
  auto* input = palette->findChild<QLineEdit*>("paletteInput");
  auto* list = palette->findChild<QTreeWidget*>("paletteList");
  EXPECT_EQ(input->text(), "전체 화면");
  EXPECT_EQ(list->topLevelItem(0)->text(1), "전체 화면");
  palette->hide();
  // Ctrl+K(app.palette) 도 같은 팔레트
  registry.action("app.palette")->trigger();
  EXPECT_TRUE(palette->isVisible());
  EXPECT_TRUE(input->text().isEmpty());

  // 화면 결과 — 설치된 설정 페이지는 켜지고 고르면 연다(settings.open {page:'shortcuts'}), 의도가 없는 화면은 '준비 중'
  input->setText("단축키");
  int screen_row = -1;
  for (int i = 0; i < list->topLevelItemCount(); ++i)
    if (list->topLevelItem(i)->text(0) == "화면" && list->topLevelItem(i)->text(1) == "단축키") screen_row = i;
  ASSERT_GE(screen_row, 0);
  list->setCurrentItem(list->topLevelItem(screen_row));
  QTest::keyClick(input, Qt::Key_Return);
  EXPECT_EQ(window.currentSettingsPage(), "shortcuts");
  auto* page = qobject_cast<ShortcutsPage*>(window.settingsPage("shortcuts"));
  ASSERT_NE(page, nullptr);
  EXPECT_EQ(page->objectName(), "S15");
  palette->popupWithQuery("E-map");
  ASSERT_GT(list->topLevelItemCount(), 0);
  EXPECT_EQ(list->topLevelItem(0)->text(1), "E-map");
  EXPECT_TRUE(list->topLevelItem(0)->toolTip(1).startsWith("준비 중"));
  palette->hide();

  // F1(help.shortcuts) = 도움말 덮개 · [단축키 바꾸기…] = 설정 페이지
  auto* help = window.findChild<ShortcutHelp*>("shortcutHelp");
  ASSERT_NE(help, nullptr);
  EXPECT_FALSE(help->isVisible());
  registry.action("help.shortcuts")->trigger();
  EXPECT_TRUE(help->isVisible());
  registry.action("help.shortcuts")->trigger();
  EXPECT_FALSE(help->isVisible());
  page->findChild<QPushButton*>("S15-help")->click();
  EXPECT_TRUE(help->isVisible());
  help->hide();
}
