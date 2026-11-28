#include "ui/main_window.h"

#include <algorithm>
#include <utility>

#include <algorithm>
#include <utility>

#include <QApplication>
#include <QDialog>
#include <QDateTime>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QSignalBlocker>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/product.h"
#include "ui/app_bar.h"
#include "ui/help_button.h"
#include "ui/kit/format_time.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui {

namespace {
constexpr int kSettingsNavWidth = 220;
constexpr int kPageRole = Qt::UserRole;  // 설정 목록 항목의 페이지 id(묶음 머리는 비어 있음)
}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
  // 주 이벤트 고리의 단계 — 처음 도는 0 타이머에서 잰다(로그아웃 때 버린 페이지를 지워도 되는 때를 가린다)
  QTimer::singleShot(0, this, [this] { base_loop_level_ = QThread::currentThread()->loopLevel(); });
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
  buildStatusBar();

  // F6 · Shift+F6: 구역 순환(디자인 시스템 10.2 — AppBar → 왼쪽 도크 → 중앙 → 오른쪽 도크 → 상태 표시줄)
  const std::pair<QKeySequence, int> keys[] = {{QKeySequence(Qt::Key_F6), 1}, {QKeySequence(Qt::SHIFT | Qt::Key_F6), -1}};
  for (const auto& [key, step] : keys) {
    auto* sc = new QShortcut(key, this);
    sc->setObjectName(step > 0 ? QStringLiteral("regionNext") : QStringLiteral("regionPrev"));
    connect(sc, &QShortcut::activated, this, [this, step] { cycleRegion(step); });
  }
}

QList<QWidget*> MainWindow::focusRegions() const {
  QList<QWidget*> left, right;
  for (QDockWidget* d : findChildren<QDockWidget*>(Qt::FindDirectChildrenOnly)) {
    if (!d->isVisible()) continue;
    const Qt::DockWidgetArea area = dockWidgetArea(d);
    (area == Qt::RightDockWidgetArea ? right : left) << d;
  }
  auto byPos = [](QWidget* a, QWidget* b) { return std::pair(a->y(), a->x()) < std::pair(b->y(), b->x()); };
  std::sort(left.begin(), left.end(), byPos);
  std::sort(right.begin(), right.end(), byPos);
  QList<QWidget*> out{app_bar_};
  out << left << split_ << right << statusBar();
  return out;
}

void MainWindow::cycleRegion(int step) {
  const QList<QWidget*> regions = focusRegions();
  QWidget* focus = QApplication::focusWidget();
  int at = -1;
  for (int i = 0; i < regions.size(); ++i)
    if (focus && (regions[i] == focus || regions[i]->isAncestorOf(focus))) at = i;
  const int n = static_cast<int>(regions.size());
  for (int k = 1; k <= n; ++k) {
    QWidget* region = regions[((at + step * k) % n + n) % n];
    // 그 구역에서 탭 순서상 첫 번째로 포커스를 받을 수 있는 위젯
    QWidget* w = region;
    for (int guard = 0; guard < 4096; ++guard) {
      w = w->nextInFocusChain();
      if (w == region) break;
      if (region->isAncestorOf(w) && w->isVisible() && w->isEnabled() && (w->focusPolicy() & Qt::TabFocus)) {
        w->setFocus(Qt::ShortcutFocusReason);  // 키보드 이동 — 포커스 링이 보인다
        return;
      }
    }
  }
}

void MainWindow::buildStatusBar() {
  // 상태 표시줄(S1-16 · 캔버스 Main 아래 줄): 화면 · 조립이 넣는 항목(addStatusWidget) → ? 설명 → (빈 칸) →
  // [시스템 상태] · 현재 시각. 높이 24 · ch 바탕 · 11.5 tx3 은 앱 QSS(QStatusBar)가 준다.
  // 줄 전체를 늘어나는 영구 위젯 하나로 둔다 — 보통 위젯은 showMessage 동안 숨고, 영구 위젯만으로는 항목이 오른쪽에
  // 붙는다(캔버스는 왼쪽부터). 그래서 임시 글(showNotice)도 이 줄 안의 statusNotice 에 보인다.
  QStatusBar* bar = statusBar();
  bar->setSizeGripEnabled(false);
  status_tail_ = new QWidget(bar);
  status_tail_->setObjectName(QStringLiteral("statusTail"));
  auto* box = new QHBoxLayout(status_tail_);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);
  status_items_ = new QHBoxLayout;
  status_items_->setContentsMargins(0, 0, 0, 0);
  status_items_->setSpacing(0);
  box->addLayout(status_items_);
  auto* help = new HelpButton(
      QStringLiteral("상태 표시줄"),
      QStringLiteral("연결은 영상이 들어오는 카메라 수, 녹화는 최근 세그먼트를 실제로 닫은 카메라 수입니다. 둘이 다르면 연결됐지만 "
                     "녹화가 안 되는 카메라가 있습니다."),
      QStringLiteral("타일의 REC 도 같은 기준입니다(녹화 안 됨 = 연결만 됨). 저장 사용률 · 예상 보존 · 복제 지연은 서버 값이며, "
                     "주의 이상이면 늘 보입니다. 시스템 상태를 누르면 S18 로 갑니다."),
      status_tail_);
  // E2E 가 여러 ? 중 이것을 이름으로 고르게(모양은 QSS 가 helpButton 과 같게 준다)
  help->setObjectName(QStringLiteral("statusHelp"));
  help->setOpensUp(true);  // 창 아래 끝 — 캔버스 up
  box->addSpacing(metrics::kSpaceMd);  // 항목 글 끝 ~ ? = 8(항목 오른쪽 안쪽 여백) + 8 = 캔버스 gap 16
  box->addWidget(help);
  notice_ = new QLabel(status_tail_);
  notice_->setObjectName(QStringLiteral("statusNotice"));
  connect(bar, &QStatusBar::messageChanged, notice_, &QLabel::setText);
  box->addWidget(notice_, 1);
  // [시스템 상태] — 시스템 상태 창(S18, 도구 창 id "health")이 등록돼 있을 때만 보인다
  health_link_ = new QToolButton(status_tail_);
  health_link_->setObjectName(QStringLiteral("statusSystemHealth"));
  health_link_->setText(QStringLiteral("시스템 상태"));
  health_link_->setAutoRaise(true);
  health_link_->setCursor(Qt::PointingHandCursor);  // 링크만 손 모양(디자인 시스템 11절)
  health_link_->hide();
  connect(health_link_, &QToolButton::clicked, this, [this] { openToolWindow(QStringLiteral("health")); });
  box->addWidget(health_link_);
  clock_ = new QLabel(status_tail_);
  clock_->setObjectName(QStringLiteral("statusClock"));
  QFont mono = monoFont(metrics::kTextSm);
  setTabularNumbers(mono);
  clock_->setFont(mono);
  box->addWidget(clock_);
  bar->addPermanentWidget(status_tail_, 1);
  auto tick = [this] { clock_->setText(kit::formatTime(QDateTime::currentMSecsSinceEpoch() * 1000)); };
  tick();
  auto* timer = new QTimer(this);
  timer->setInterval(1000);
  connect(timer, &QTimer::timeout, this, tick);
  timer->start();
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

void MainWindow::addStatusWidget(QWidget* widget) {
  // 항목은 ? 앞에 더한 차례로(왼쪽부터) — ? · 알림 · [시스템 상태] · 시각은 늘 그 뒤
  status_items_->addWidget(widget);
  // QStatusBar::addPermanentWidget 처럼 — 부르는 쪽이 일부러 숨긴 항목(statusPending 등)은 숨긴 채로
  if (!widget->testAttribute(Qt::WA_WState_ExplicitShowHide) || !widget->isHidden()) widget->show();
}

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
    // 마우스로 고르면 현재 항목 · 선택이 함께 바뀐다 — 이미 연 페이지는 다시 열지 않는다(settingsPageOpened 한 번)
    if (item && !item->data(kPageRole).toString().isEmpty() && item->data(kPageRole).toString() != current_settings_)
      openSettingsPage(item->data(kPageRole).toString());
  });
  // UIA SelectionItem(화면 읽기 · 자동화)은 현재 항목을 바꾸지 않고 선택만 바꾼다 — 그때도 연다(U-046 시연 결함 1)
  connect(settings_nav_, &QListWidget::itemSelectionChanged, this, [this] {
    const QList<QListWidgetItem*> picked = settings_nav_->selectedItems();
    const QString id = picked.isEmpty() ? QString() : picked.first()->data(kPageRole).toString();
    if (!id.isEmpty() && id != current_settings_) openSettingsPage(id);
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

void MainWindow::removeSettingsPage(const QString& page_id) {
  auto it = std::find_if(settings_.begin(), settings_.end(), [&](const SettingsPage& s) { return s.id == page_id; });
  if (it == settings_.end()) return;
  if (it->widget) {
    settings_stack_->removeWidget(it->widget);
    it->widget->deleteLater();  // 권한이 사라진 화면 — 데이터를 남기지 않는다
  }
  settings_.erase(it);
  if (current_settings_ == page_id) current_settings_.clear();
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
  if (id == QStringLiteral("health")) health_link_->show();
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

void MainWindow::dropBuiltPages() {
  for (SettingsPage& s : settings_) {
    if (!s.widget) continue;
    settings_stack_->removeWidget(s.widget);
    s.widget->hide();
    s.widget->setEnabled(false);
    dropped_ << s.widget;
    s.widget = nullptr;
  }
  current_settings_.clear();
  for (auto& [id, t] : tools_) {
    if (!t.window) continue;
    t.window->hide();
    t.window->setEnabled(false);
    dropped_ << t.window;
    t.window = nullptr;
  }
  rebuildSettingsNav();
  // 버린 페이지가 띄운 모달은 닫는다(돌아온 슬롯은 아직 살아 있는 페이지에서 끝난다)
  for (QWidget* m = QApplication::activeModalWidget(); m;) {
    // 대화 상자는 별도 창이라 isAncestorOf(같은 창 안만) 로는 못 찾는다 — 부모 고리를 따라간다
    const auto ownedBy = [m](const QWidget* w) {
      for (const QObject* o = m; o; o = o->parent())
        if (o == w) return true;
      return false;
    };
    const bool ours = std::any_of(dropped_.begin(), dropped_.end(), [&](const QPointer<QWidget>& w) { return w && ownedBy(w); });
    if (!ours) break;
    // Escape 단추가 없는 QMessageBox 는 close() 를 무시한다 — 대화 상자는 reject() 로 닫는다(리뷰 d543 MINOR)
    if (auto* dialog = qobject_cast<QDialog*>(m))
      dialog->reject();
    else
      m->close();
    QWidget* next = QApplication::activeModalWidget();
    m = next == m ? nullptr : next;
  }
  purgeDropped();
}

void MainWindow::purgeDropped() {
  const int level = QThread::currentThread()->loopLevel();
  if (base_loop_level_ < 0 || level > base_loop_level_ || QApplication::activeModalWidget()) {
    // 모달 · 중첩 고리 안 — 그 고리가 풀린 뒤 다시 본다(그 안에서 지우면 돌아온 슬롯이 해제된 페이지를 쓴다)
    QTimer::singleShot(100, this, &MainWindow::purgeDropped);  // 남의 모달이 오래 열려 있어도 바쁜 대기가 되지 않게
    return;
  }
  for (const QPointer<QWidget>& w : std::exchange(dropped_, {}))
    if (w) w->deleteLater();
}

QWidget* MainWindow::toolWindow(const QString& id) const {
  auto it = tools_.find(id);
  return it != tools_.end() ? it->second.window : nullptr;
}

}  // namespace nvr::client::ui
