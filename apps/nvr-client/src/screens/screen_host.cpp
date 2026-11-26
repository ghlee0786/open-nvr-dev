#include "screens/screen_host.h"

#include <utility>

#include <QAction>
#include <QDockWidget>

#include "actions/action_registry.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

ScreenHost::ScreenHost(ui::MainWindow* window, actions::ActionRegistry* actions, QObject* parent)
    : QObject(parent), window_(window), actions_(actions) {
  registerIntent(QStringLiteral("settings.open"), [this](const QVariantMap& args) {
    const QString page = args.value(QStringLiteral("page")).toString();
    if (!window_->openSettingsPage(page) && !page.isEmpty()) window_->showNotice(QStringLiteral("준비 중"));
  });
}

void ScreenHost::setWorkspacePage(Workspace w, QWidget* page) { window_->setWorkspaceWidget(w, page); }

QDockWidget* ScreenHost::addLeftDock(const QString& id, const QString& title, QWidget* widget) {
  return window_->addDock(Qt::LeftDockWidgetArea, id, title, widget);
}

QDockWidget* ScreenHost::addRightDock(const QString& id, const QString& title, QWidget* widget) {
  return window_->addDock(Qt::RightDockWidgetArea, id, title, widget);
}

void ScreenHost::addBottomPanel(Workspace w, QWidget* panel) { window_->setBottomPanel(w, panel); }

void ScreenHost::addSettingsPage(const QString& page_id, const QString& title, const QString& group,
                                 Factory factory) {
  window_->addSettingsPage(page_id, title, group, std::move(factory));
  // "관리" 메뉴의 "<페이지 이름>…" — 설정 목록에 넣은 페이지만 메뉴에도 생긴다(권한이 있어야 넣는 페이지는 메뉴도 같이 따른다)
  const QString action_id = settingsPageActionId(page_id);
  const bool fresh = !actions_->action(action_id);
  QAction* a = actions_->add({action_id, title + QStringLiteral("…"), {}, actions::Scope::Global});
  a->setEnabled(true);  // removeSettingsPage 로 껐던 것을 다시 넣을 때
  if (fresh) {
    window_->addAction(a);  // 사용자가 키를 붙이면 눌리게
    connect(a, &QAction::triggered, this,
            [this, page_id] { invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), page_id}}); });
  }
  addMenuAction(QStringLiteral("관리"), action_id, group);
}

void ScreenHost::removeSettingsPage(const QString& page_id) {
  window_->removeSettingsPage(page_id);
  const QString action_id = settingsPageActionId(page_id);
  if (QAction* a = actions_->action(action_id)) a->setEnabled(false);  // 사용자가 붙인 키 · 팔레트로도 열리지 않게
  for (auto& [menu, items] : menus_)
    if (items.removeAll(action_id) > 0) groups_.erase(action_id);
  emit menuChanged();
}

QString ScreenHost::settingsPageActionId(const QString& page_id) { return QStringLiteral("settings.page.") + page_id; }

QString ScreenHost::toolWindowActionId(const QString& id) { return QStringLiteral("window.tool.") + id; }

void ScreenHost::addToolWindow(const QString& id, const QString& title, Factory factory) {
  window_->addToolWindow(id, title, std::move(factory));
  const QString action_id = toolWindowActionId(id);
  const bool fresh = !actions_->action(action_id);
  QAction* a = actions_->add({action_id, title, {}, actions::Scope::Global});
  if (fresh) {
    window_->addAction(a);  // 사용자가 키를 붙이면 눌리게
    connect(a, &QAction::triggered, this, [this, id] { window_->openToolWindow(id); });
  }
  addMenuAction(QStringLiteral("창"), action_id);
}

QStringList ScreenHost::menuNames() {
  return {QStringLiteral("파일"), QStringLiteral("보기"), QStringLiteral("카메라"), QStringLiteral("재생"),
          QStringLiteral("이벤트"), QStringLiteral("도구"), QStringLiteral("관리"), QStringLiteral("창"),
          QStringLiteral("도움말")};
}

void ScreenHost::addMenuAction(const QString& menu, const QString& action_id, const QString& group) {
  Q_ASSERT_X(menuNames().contains(menu), "ScreenHost::addMenuAction", "모르는 메뉴");
  QStringList& items = menus_[menu];
  if (items.contains(action_id)) return;
  items << action_id;
  if (!group.isEmpty()) groups_[action_id] = group;
  emit menuChanged();
}

QString ScreenHost::menuGroup(const QString& action_id) const {
  auto it = groups_.find(action_id);
  return it != groups_.end() ? it->second : QString();
}

QStringList ScreenHost::menuActions(const QString& menu) const {
  auto it = menus_.find(menu);
  return it != menus_.end() ? it->second : QStringList();
}

void ScreenHost::registerIntent(const QString& id, Intent handler) { intents_[id] = std::move(handler); }

bool ScreenHost::hasIntent(const QString& id) const { return intents_.count(id) > 0; }

void ScreenHost::invoke(const QString& id, const QVariantMap& args) {
  auto it = intents_.find(id);
  if (it == intents_.end()) {
    window_->showNotice(QStringLiteral("준비 중"));
    return;
  }
  it->second(args);
}

QWidget* ScreenHost::overlayParent() const { return window_; }

}  // namespace nvr::client::screens
