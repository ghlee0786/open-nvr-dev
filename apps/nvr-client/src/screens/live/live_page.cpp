#include "screens/live/live_page.h"

#include <algorithm>
#include <utility>

#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QSignalBlocker>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "layout/layout_model.h"
#include "screens/live/live_presets.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::live {

namespace m = ui::metrics;

layout::Layout withTabRestored(layout::Layout l, const layout::Tab& tab, int index, bool active) {
  if (std::any_of(l.tabs.begin(), l.tabs.end(), [&](const layout::Tab& t) { return t.id == tab.id; })) return l;
  const int at = std::clamp(index, 0, static_cast<int>(l.tabs.size()));
  l.tabs.insert(l.tabs.begin() + at, tab);
  if (active || l.active_tab.empty()) l.active_tab = tab.id;
  return l;
}

QString tabMeta(const layout::Tab& tab) {
  const QString preset = presetOf(tab.grid);
  QString split = QStringLiteral("%1×%2").arg(tab.grid.rows).arg(tab.grid.cols);
  for (const GridPreset& p : gridPresets())
    if (p.id == preset && !p.big.isEmpty()) split = p.name;
  return split + (tab.in_rotation ? QStringLiteral(" · 순환 %1초").arg(tab.dwell_s) : QStringLiteral(" · 순환 안 함"));
}

LivePage::LivePage(layout::LayoutModel* model, GridFactory make_grid, DetachedProbe detached, QWidget* parent)
    : QWidget(parent), model_(model), make_grid_(std::move(make_grid)), detached_(std::move(detached)),
      tab_bar_(new QTabBar(this)), new_tab_(new QToolButton(this)), status_(new QLabel(this)),
      layout_(new QVBoxLayout(this)) {
  setObjectName(QStringLiteral("livePage"));
  layout_->setContentsMargins(0, 0, 0, 0);
  layout_->setSpacing(0);

  // 탭 바 줄 — 위젯은 모두 이 화면의 직접 자식으로 둔다(탭 바의 부모가 라이브 화면이어야 한다)
  auto* row = new QHBoxLayout;
  row->setContentsMargins(m::kSpaceMd, m::kSpaceSm, m::kSpaceMd, 0);
  row->setSpacing(m::kSpace2xs);
  tab_bar_->setObjectName(QStringLiteral("liveTabs"));
  tab_bar_->setExpanding(false);
  tab_bar_->setDrawBase(false);
  tab_bar_->setTabsClosable(false);  // 닫기 단추는 refreshCloseButtons 가 활성 탭에만 단다
  tab_bar_->setMovable(true);
  tab_bar_->setContextMenuPolicy(Qt::CustomContextMenu);
  new_tab_->setObjectName(QStringLiteral("S1-09-new"));
  new_tab_->setText(QStringLiteral("+"));
  new_tab_->setFont(ui::uiFont(m::kTextMd));
  new_tab_->setAutoRaise(true);
  new_tab_->setAccessibleName(QStringLiteral("새 탭"));
  new_tab_->setToolTip(QStringLiteral("새 탭 (Ctrl+T)"));
  new_tab_->setFixedSize(m::kControl, m::kControl);
  status_->setObjectName(QStringLiteral("S1-09-status"));
  status_->setFont(ui::uiFont(m::kTextSm));
  row->addWidget(tab_bar_, 0, Qt::AlignBottom);
  row->addWidget(new_tab_, 0, Qt::AlignVCenter);
  row->addStretch(1);
  row->addWidget(status_, 0, Qt::AlignVCenter);
  layout_->addLayout(row);
  setAttribute(Qt::WA_StyledBackground);
  setStatusText({});

  connect(tab_bar_, &QTabBar::currentChanged, this, [this](int i) {
    if (i >= 0) model_->setActiveTab(tab_bar_->tabData(i).toString());
    refreshCloseButtons();
  });
  connect(tab_bar_, &QTabBar::tabCloseRequested, this,
          [this](int i) { closeTab(tab_bar_->tabData(i).toString()); });
  connect(tab_bar_, &QTabBar::tabMoved, this, [this](int, int to) {
    const QString id = tab_bar_->tabData(to).toString();
    const QSignalBlocker block(tab_bar_);  // 모델이 tabsChanged 로 탭 바를 다시 그린다
    model_->moveTab(id, to);
  });
  connect(tab_bar_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    const int i = tab_bar_->tabAt(pos);
    if (i < 0) return;
    if (QMenu* menu = tabMenu(tab_bar_->tabData(i).toString())) menu->popup(tab_bar_->mapToGlobal(pos));
  });
  connect(new_tab_, &QToolButton::clicked, this, [this] {
    // 새 탭은 지금 탭의 분할 모양을 따른다(카메라 없이 — 캔버스 addTab: 같은 프리셋의 빈 칸 + 빈 탭 안내)
    const layout::Tab* cur = model_->tab(qs(model_->layout().active_tab));
    const QString shape = cur ? presetOf(cur->grid) : QString();
    const QString id = model_->addTab(newTabName(model_->layout()));
    if (!shape.isEmpty()) applyGridPreset(model_, id, shape);
    model_->setActiveTab(id);
  });

  connect(model_, &layout::LayoutModel::tabsChanged, this, &LivePage::trackTabs);
  connect(model_, &layout::LayoutModel::changed, this, [this] {
    // 되돌리기에 쓸 탭 내용은 바뀔 때마다 새로 둔다. 서버 판 · 되돌리기(replace)는 tabsChanged 를 내지 않으므로
    // 닫힘으로 세지 않는다.
    last_tabs_ = model_->layout().tabs;
    last_active_ = model_->layout().active_tab;
    // 메타(분할 · 순환)는 그리드 · 탭 설정이 바뀔 때마다 툴팁에 다시 쓴다
    for (int i = 0; i < tab_bar_->count(); ++i)
      if (const layout::Tab* t = model_->tab(tab_bar_->tabData(i).toString()))
        tab_bar_->setTabToolTip(i, qs(t->name) + QStringLiteral(" — ") + tabMeta(*t));
  });
  last_tabs_ = model_->layout().tabs;
  last_active_ = model_->layout().active_tab;
}

gridview::GridView* LivePage::activeGrid() const { return grid_; }

QString LivePage::activeTab() const { return qs(model_->layout().active_tab); }

void LivePage::setStatusText(const QString& text, bool warn) {
  // 스타일은 #livePage 전체(타일까지)에 입히므로 같은 값이면 바로 돌아간다
  if (status_warn_ == int(warn) && status_->text() == text) return;
  status_warn_ = warn;
  status_->setText(text);
  ui::kit::setThemedStyle(this, QStringLiteral("#livePage { background: {{bg}}; }"
                                               " #liveTabs { background: transparent; }"
                                               " #liveTabs::tab { background: transparent; color: {{tx3}}; border: 1px solid transparent;"
                                               "   border-bottom: none; border-top-left-radius: {{r-md}}; border-top-right-radius: {{r-md}};"
                                               "   padding: 0 {{p-btn}}; min-height: {{h-tab}}; margin-right: 2px; }"
                                               " #liveTabs::tab:selected { background: {{bg}}; color: {{tx}}; border-color: {{ln2}}; }"
                                               " #liveTabs::tab:hover:!selected { color: {{tx}}; }"
                                               " #S1-09-status { color: %1; }")
                                    .arg(warn ? QStringLiteral("{{evt}}") : QStringLiteral("{{tx3}}")));
  // 스타일을 다시 입힌 뒤의 글꼴로 폭을 잡는다 — 탭이 늘어도 글이 잘리지 않게(빈 탭에서 "자동 저장됨 0…" 으로 잘렸다)
  status_->ensurePolished();
  status_->setMinimumWidth(status_->sizeHint().width());
}

QString LivePage::statusText() const { return status_->text(); }

void LivePage::setLocked(bool locked) {
  tab_bar_->setEnabled(!locked);
  new_tab_->setEnabled(!locked);
}

QString LivePage::newTabName(const layout::Layout& l) {
  const auto taken = [&](const QString& name) {
    return std::any_of(l.tabs.begin(), l.tabs.end(), [&](const layout::Tab& t) { return qs(t.name) == name; });
  };
  QString name = QStringLiteral("새 탭");
  for (int n = 2; taken(name); ++n) name = QStringLiteral("새 탭 %1").arg(n);
  return name;
}

void LivePage::paintEvent(QPaintEvent* event) {
  QWidget::paintEvent(event);
  // 탭 바 줄 = 도구줄 바탕 + 아래 선(캔버스 tabBarStyle). 활성 탭은 그 선을 덮어 아래 그리드와 이어진다.
  const int bottom = tab_bar_->geometry().bottom() + 1;
  QPainter g(this);
  const auto& theme = ui::ThemeManager::instance();
  g.fillRect(QRect(0, 0, width(), bottom), theme.color(u"tb"));
  g.fillRect(QRect(0, bottom - 1, width(), 1), theme.color(u"ln"));
}

void LivePage::refreshCloseButtons() {
  const bool closable = tab_bar_->count() > 1;
  for (int i = 0; i < tab_bar_->count(); ++i) {
    auto* b = qobject_cast<QToolButton*>(tab_bar_->tabButton(i, QTabBar::RightSide));
    const QString id = tab_bar_->tabData(i).toString();
    if (!b || b->property("tab").toString() != id) {
      b = ui::kit::iconButton(QStringLiteral("x"), QStringLiteral("탭 닫기"), tab_bar_, ui::kit::IconSize::Small,
                              QKeySequence(QStringLiteral("Ctrl+W")));
      b->setObjectName(QStringLiteral("S1-09-close-") + id);
      b->setProperty("tab", id);
      b->setFixedSize(m::kIconMd, m::kIconMd);
      connect(b, &QToolButton::clicked, this, [this, id] { closeTab(id); });
      tab_bar_->setTabButton(i, QTabBar::RightSide, b);
    }
    b->setVisible(closable && i == tab_bar_->currentIndex());
  }
}

QString LivePage::selectedCamera() const {
  if (!grid_ || !grid_->currentCell()) return {};
  const QPoint at = *grid_->currentCell();
  const gridview::TileWidget* tile = grid_->tileAt(at.y(), at.x());
  return tile ? tile->camera() : QString();
}

void LivePage::closeTab(const QString& tab) {
  if (model_->layout().tabs.size() > 1) model_->removeTab(tab);  // 마지막 탭은 남긴다(탭 닫기 동작과 같다)
}

void LivePage::trackTabs() {
  // 사본으로 돈다 — tabClosed 를 받은 쪽이 모델을 바꾸면(닫은 뒤 첫 탭 활성) changed 가 last_tabs_ 를 새로 쓴다
  const std::vector<layout::Tab> before = last_tabs_;
  const std::string before_active = last_active_;
  const std::vector<layout::Tab> now = model_->layout().tabs;
  for (size_t i = 0; i < before.size(); ++i) {
    const layout::Tab& old = before[i];
    if (std::any_of(now.begin(), now.end(), [&](const layout::Tab& t) { return t.id == old.id; })) continue;
    emit tabClosed(old, static_cast<int>(i), old.id == before_active);
  }
}

QMenu* LivePage::tabMenu(const QString& tab) {
  const layout::Tab* t = model_->tab(tab);
  if (!t) return nullptr;
  delete menu_;
  menu_ = new QMenu(this);
  menu_->setObjectName(QStringLiteral("S1-09-menu"));
  const auto add = [this](const QString& id, const QString& text, auto fn) {
    QAction* a = menu_->addAction(text);
    a->setObjectName(id);
    connect(a, &QAction::triggered, this, fn);
    return a;
  };
  add(QStringLiteral("S1-09-menu-detach"), QStringLiteral("다음 모니터로 분리"), [this, tab] { emit detachRequested(tab, 1); });
  add(QStringLiteral("S1-09-menu-detach-prev"), QStringLiteral("이전 모니터로 분리"),
      [this, tab] { emit detachRequested(tab, -1); });
  menu_->addSeparator();
  add(QStringLiteral("S1-09-menu-rename"), QStringLiteral("이름 바꾸기"), [this, tab] { emit renameRequested(tab); });
  add(QStringLiteral("S1-09-menu-edit"), QStringLiteral("그리드 편집"), [this, tab] { emit gridEditRequested(tab); });
  const bool in = t->in_rotation;
  add(QStringLiteral("S1-09-menu-rotation"), in ? QStringLiteral("순환에서 빼기") : QStringLiteral("순환에 넣기"),
      [this, tab, in] { model_->setTabInRotation(tab, !in); });
  menu_->addSeparator();
  QAction* close = add(QStringLiteral("S1-09-menu-close"), QStringLiteral("탭 닫기"), [this, tab] { closeTab(tab); });
  close->setEnabled(model_->layout().tabs.size() > 1);
  return menu_;
}

void LivePage::refreshTabs() {
  const QSignalBlocker block(tab_bar_);
  const auto& tabs = model_->layout().tabs;
  bool same = tab_bar_->count() == static_cast<int>(tabs.size());
  for (int i = 0; same && i < tab_bar_->count(); ++i)
    same = tab_bar_->tabData(i).toString() == qs(tabs[static_cast<size_t>(i)].id) &&
           tab_bar_->tabText(i) == qs(tabs[static_cast<size_t>(i)].name);
  if (same) {
    // 끌어서 옮긴 직후에는 탭 바가 이미 모델과 같다 — 끄는 중에 탭을 다시 만들지 않는다
    for (int i = 0; i < tab_bar_->count(); ++i)
      if (tab_bar_->tabData(i).toString() == qs(model_->layout().active_tab)) tab_bar_->setCurrentIndex(i);
    refreshCloseButtons();
    return;
  }
  while (tab_bar_->count() > 0) tab_bar_->removeTab(0);
  for (const layout::Tab& t : model_->layout().tabs) {
    const int i = tab_bar_->addTab(qs(t.name));
    tab_bar_->setTabData(i, qs(t.id));
    tab_bar_->setTabToolTip(i, qs(t.name) + QStringLiteral(" — ") + tabMeta(t));
    if (t.id == model_->layout().active_tab) tab_bar_->setCurrentIndex(i);
  }
  // 마지막 탭은 닫지 않는다 — 닫기 단추는 탭이 둘 이상일 때 활성 탭에만
  refreshCloseButtons();
}

void LivePage::showActiveTab() {
  const QString tab = activeTab();
  const bool detached = !tab.isEmpty() && detached_(tab);
  if (content_ && grid_ && grid_->tabId() == tab && !detached) return;
  if (content_ && !grid_ && content_->property("nvrTab").toString() == tab &&
      content_->property("nvrDetached").toBool() == detached)
    return;
  delete content_;  // 그리드면 그 라이브를 닫는다
  grid_ = nullptr;
  if (!tab.isEmpty() && !detached) {
    grid_ = make_grid_(tab);
    content_ = grid_;
    // 빈 탭 안내의 [분할 편집] 신호는 타일 쪽 작업이 병렬로 넣는 중이라 없는 판도 있다 — 있을 때만 잇는다
    if (grid_->metaObject()->indexOfSignal("gridEditRequested(QString)") >= 0)
      connect(grid_, SIGNAL(gridEditRequested(QString)), this, SIGNAL(gridEditRequested(QString)));
    connect(grid_, &gridview::GridView::selectionChanged, this, [this] { emit selectedCameraChanged(selectedCamera()); });
  } else {
    auto* label = new QLabel(detached ? QStringLiteral("이 탭은 분리된 창에 표시 중이다") : QStringLiteral("탭이 없다"));
    label->setAlignment(Qt::AlignCenter);
    label->setProperty("nvrTab", tab);
    label->setProperty("nvrDetached", detached);
    content_ = label;
  }
  layout_->addWidget(content_, 1);
  if (grid_) grid_->setFocus();
  emit gridChanged(grid_);
  emit selectedCameraChanged(selectedCamera());
}

}  // namespace nvr::client::screens::live
