#include "ui/main_window.h"

#include <algorithm>
#include <utility>

#include <QDockWidget>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QVBoxLayout>

#include "common/product.h"
#include "ui/app_bar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui {

namespace {
constexpr int kSettingsNavWidth = 220;
constexpr int kPageRole = Qt::UserRole;  // 설정 목록 항목의 페이지 id(묶음 머리는 비어 있음)
}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
  setWindowTitle(QString::fromUtf8(kProductName));
  app_bar_ = new AppBar(this);
  setMenuWidget(app_bar_);
  connect(app_bar_, &AppBar::workspaceRequested, this, &MainWindow::setWorkspace);

  left_ = new QDockWidget(QStringLiteral("카메라"), this);
  left_->setObjectName(QStringLiteral("dockLeft"));
  addDockWidget(Qt::LeftDockWidgetArea, left_);
  right_ = new QDockWidget(QStringLiteral("이벤트"), this);
  right_->setObjectName(QStringLiteral("dockRight"));
  addDockWidget(Qt::RightDockWidgetArea, right_);

  // 중앙 = 작업 공간 화면 위 · 하단 패널 아래. 도크는 창 높이 전체를 쓰고 하단 패널은 중앙 폭만 쓴다.
  split_ = new QSplitter(Qt::Vertical, this);
  split_->setObjectName(QStringLiteral("centralSplit"));
  split_->setChildrenCollapsible(false);
  stack_ = new QStackedWidget(split_);
  stack_->setObjectName(QStringLiteral("workspaceStack"));
  bottom_ = new QStackedWidget(split_);
  bottom_->setObjectName(QStringLiteral("bottomPanel"));
  bottom_->hide();
  split_->addWidget(stack_);
  split_->addWidget(bottom_);
  split_->setStretchFactor(0, 1);
  setCentralWidget(split_);
  for (Workspace w : {Workspace::Live, Workspace::Playback, Workspace::Events, Workspace::Settings,
                      Workspace::Diagnostics}) {
    auto* placeholder = new QLabel(workspaceName(w) + QStringLiteral(" — 준비 중"), stack_);
    placeholder->setObjectName(QStringLiteral("placeholder_") + workspaceId(w));
    placeholder->setAlignment(Qt::AlignCenter);
    pages_[w] = placeholder;
    stack_->addWidget(placeholder);
  }
  stack_->setCurrentWidget(pages_[workspace_]);
  app_bar_->setWorkspace(workspace_);
  statusBar();  // 상태 표시줄을 처음부터 보이게 만든다
}

void MainWindow::setWorkspaceWidget(Workspace w, QWidget* widget) {
  QWidget* old = pages_[w];
  if (old == widget) return;
  stack_->insertWidget(stack_->indexOf(old), widget);
  pages_[w] = widget;
  if (w == workspace_) stack_->setCurrentWidget(widget);
  stack_->removeWidget(old);
  old->deleteLater();
}

void MainWindow::setWorkspace(Workspace w) {
  app_bar_->setWorkspace(w);
  // 설정을 처음 열면 목록의 첫 페이지를 연다(빈 오른쪽을 보이지 않게)
  if (w == Workspace::Settings && current_settings_.isEmpty() && !settings_.empty()) {
    openSettingsPage(settingsPageIds().constFirst());
    return;
  }
  if (w == workspace_) return;
  workspace_ = w;
  stack_->setCurrentWidget(pages_[w]);
  showBottomPanel();
  emit workspaceChanged(w);
}

void MainWindow::showNotice(const QString& text, int ms) { statusBar()->showMessage(text, ms); }

void MainWindow::addStatusWidget(QWidget* widget) { statusBar()->addPermanentWidget(widget); }

QDockWidget* MainWindow::addDock(Qt::DockWidgetArea area, const QString& id, const QString& title, QWidget* widget) {
  if (auto* existing = findChild<QDockWidget*>(id, Qt::FindDirectChildrenOnly)) {
    delete existing->widget();
    existing->setWidget(widget);
    existing->setWindowTitle(title);
    return existing;
  }
  QDockWidget* first = nullptr;
  for (QDockWidget* d : findChildren<QDockWidget*>(Qt::FindDirectChildrenOnly))
    if (d != left_ && d != right_ && dockWidgetArea(d) == area) {
      first = d;
      break;
    }
  auto* dock = new QDockWidget(title, this);
  dock->setObjectName(id);
  dock->setWidget(widget);
  addDockWidget(area, dock);
  if (first) tabifyDockWidget(first, dock);
  // 빈 기본 도크는 화면이 그 자리에 도크를 넣으면 숨긴다
  if (area == Qt::LeftDockWidgetArea && !left_->widget()) left_->hide();
  if (area == Qt::RightDockWidgetArea && !right_->widget()) right_->hide();
  return dock;
}

void MainWindow::setBottomPanel(Workspace w, QWidget* widget) {
  if (QWidget* old = bottomPanel(w); old && old != widget) {
    bottom_->removeWidget(old);
    old->deleteLater();
  }
  bottoms_[w] = widget;
  bottom_->addWidget(widget);
  showBottomPanel();
}

QWidget* MainWindow::bottomPanel(Workspace w) const {
  auto it = bottoms_.find(w);
  return it != bottoms_.end() ? it->second : nullptr;
}

void MainWindow::showBottomPanel() {
  QWidget* panel = bottomPanel(workspace_);
  if (panel) bottom_->setCurrentWidget(panel);
  bottom_->setVisible(panel != nullptr);
}

void MainWindow::ensureSettingsWorkspace() {
  if (settings_nav_) return;
  auto* page = new QWidget;
  page->setObjectName(QStringLiteral("settingsWorkspace"));
  auto* box = new QHBoxLayout(page);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);
  settings_nav_ = new QListWidget(page);
  settings_nav_->setObjectName(QStringLiteral("settingsNav"));
  settings_nav_->setFixedWidth(kSettingsNavWidth);
  settings_stack_ = new QStackedWidget(page);
  settings_stack_->setObjectName(QStringLiteral("settingsStack"));
  box->addWidget(settings_nav_);
  box->addWidget(settings_stack_, 1);
  connect(settings_nav_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
    if (item && !item->data(kPageRole).toString().isEmpty()) openSettingsPage(item->data(kPageRole).toString());
  });
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, settings_nav_, [this] { rebuildSettingsNav(); });
  setWorkspaceWidget(Workspace::Settings, page);
}

QStringList MainWindow::settingsPageIds() const {
  QStringList groups, out;
  for (const SettingsPage& p : settings_)
    if (!groups.contains(p.group)) groups << p.group;
  for (const QString& g : groups)
    for (const SettingsPage& p : settings_)
      if (p.group == g) out << p.id;
  return out;
}

void MainWindow::rebuildSettingsNav() {
  const QSignalBlocker block(settings_nav_);
  settings_nav_->clear();
  QString group;
  for (const QString& id : settingsPageIds()) {
    const SettingsPage& p = *std::find_if(settings_.begin(), settings_.end(), [&](const SettingsPage& s) { return s.id == id; });
    if (p.group != group || settings_nav_->count() == 0) {
      group = p.group;
      if (!group.isEmpty()) {
        // 묶음 머리 — 고를 수 없는 항목(t-sm 600 tx3)
        auto* head = new QListWidgetItem(group, settings_nav_);
        head->setFlags(Qt::NoItemFlags);
        head->setFont(uiFont(metrics::kTextSm, QFont::DemiBold));
        head->setForeground(ThemeManager::instance().color(u"tx3"));
      }
    }
    auto* item = new QListWidgetItem(p.title, settings_nav_);
    item->setData(kPageRole, p.id);
    item->setSizeHint(QSize(0, metrics::kRow));
    if (p.id == current_settings_) settings_nav_->setCurrentItem(item);
  }
}

void MainWindow::addSettingsPage(const QString& page_id, const QString& title, const QString& group, Factory factory) {
  ensureSettingsWorkspace();
  auto it = std::find_if(settings_.begin(), settings_.end(), [&](const SettingsPage& s) { return s.id == page_id; });
  if (it != settings_.end()) {
    // 다시 등록하면 바꾼다 — 이미 만든 페이지는 다음에 열 때 새로 만든다
    if (it->widget) {
      settings_stack_->removeWidget(it->widget);
      it->widget->deleteLater();
    }
    *it = {page_id, title, group, std::move(factory), nullptr};
    if (current_settings_ == page_id) current_settings_.clear();
  } else {
    settings_.push_back({page_id, title, group, std::move(factory), nullptr});
  }
  rebuildSettingsNav();
}

bool MainWindow::openSettingsPage(const QString& page_id) {
  auto it = std::find_if(settings_.begin(), settings_.end(), [&](const SettingsPage& s) { return s.id == page_id; });
  if (it == settings_.end()) {
    setWorkspace(Workspace::Settings);
    return false;
  }
  if (!it->widget) {
    it->widget = it->factory ? it->factory() : nullptr;
    if (!it->widget) it->widget = new QLabel(it->title + QStringLiteral(" — 준비 중"));
    settings_stack_->addWidget(it->widget);
  }
  settings_stack_->setCurrentWidget(it->widget);
  current_settings_ = page_id;
  {
    const QSignalBlocker block(settings_nav_);
    for (int i = 0; i < settings_nav_->count(); ++i)
      if (settings_nav_->item(i)->data(kPageRole).toString() == page_id) settings_nav_->setCurrentRow(i);
  }
  setWorkspace(Workspace::Settings);
  emit settingsPageOpened(page_id);
  return true;
}

QWidget* MainWindow::settingsPage(const QString& page_id) const {
  for (const SettingsPage& p : settings_)
    if (p.id == page_id) return p.widget;
  return nullptr;
}

void MainWindow::addToolWindow(const QString& id, const QString& title, Factory factory) {
  ToolWindow& t = tools_[id];
  delete t.window;
  t = {title, std::move(factory), nullptr};
}

QWidget* MainWindow::openToolWindow(const QString& id) {
  auto it = tools_.find(id);
  if (it == tools_.end()) return nullptr;
  ToolWindow& t = it->second;
  if (!t.window) {
    // 주 창을 부모로 둔 최상위 창 — 다른 모니터로 옮길 수 있고 주 창과 함께 닫힌다
    t.window = new QWidget(this, Qt::Window);
    t.window->setObjectName(id);
    t.window->setWindowTitle(QStringLiteral("%1 — %2").arg(t.title, QString::fromUtf8(kProductName)));
    auto* box = new QVBoxLayout(t.window);
    box->setContentsMargins(0, 0, 0, 0);
    QWidget* content = t.factory ? t.factory() : nullptr;
    if (!content) content = new QLabel(t.title + QStringLiteral(" — 준비 중"));
    box->addWidget(content);
  }
  t.window->show();
  t.window->raise();
  t.window->activateWindow();
  return t.window;
}

QWidget* MainWindow::toolWindow(const QString& id) const {
  auto it = tools_.find(id);
  return it != tools_.end() ? it->second.window : nullptr;
}

}  // namespace nvr::client::ui
