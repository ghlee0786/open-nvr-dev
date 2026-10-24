#include "ui/app_bar.h"

#include <QButtonGroup>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/product.h"
#include "ui/icons.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui {

namespace {

constexpr ResourceKind kKinds[] = {ResourceKind::Cpu, ResourceKind::Gpu, ResourceKind::Ram, ResourceKind::Disk,
                                   ResourceKind::Net};
constexpr Workspace kWorkspaces[] = {Workspace::Live, Workspace::Playback, Workspace::Events, Workspace::Settings,
                                     Workspace::Diagnostics};

QString kindId(ResourceKind kind) {
  switch (kind) {
    case ResourceKind::Cpu: return QStringLiteral("Cpu");
    case ResourceKind::Gpu: return QStringLiteral("Gpu");
    case ResourceKind::Ram: return QStringLiteral("Ram");
    case ResourceKind::Disk: return QStringLiteral("Disk");
    case ResourceKind::Net: return QStringLiteral("Net");
  }
  return {};
}

QString scopeName(ResourceScope scope) {
  return scope == ResourceScope::ThisPc ? QStringLiteral("이 PC") : QStringLiteral("서버");
}

QToolButton* makeButton(QWidget* parent, const QString& name, const QString& text, const QString& tip = {}) {
  auto* b = new QToolButton(parent);
  b->setObjectName(name);
  b->setText(text);
  b->setToolTip(tip);
  b->setFocusPolicy(Qt::NoFocus);
  b->setIconSize(QSize(metrics::kIcon, metrics::kIcon));
  return b;
}

// 아이콘을 바꾸면서 글자 옆 배치도 함께 — TextBesideIcon 은 아이콘이 없어도 그 폭을 잡아 바가 넘친다.
void setButtonIcon(QToolButton* b, const QIcon& icon) {
  b->setIcon(icon);
  b->setToolButtonStyle(icon.isNull() ? Qt::ToolButtonTextOnly : Qt::ToolButtonTextBesideIcon);
}

// 아이콘만 있는 버튼 — 접근 이름 · 툴팁 필수
QToolButton* makeIconButton(QWidget* parent, const QString& name, const QString& icon, const QString& tip) {
  auto* b = makeButton(parent, name, {}, tip);
  b->setIcon(themedIcon(icon));
  b->setAccessibleName(tip);
  b->setToolButtonStyle(Qt::ToolButtonIconOnly);
  return b;
}

}  // namespace

QString badgeText(const ResourceMetric& metric) {
  const QString name = resourceName(metric.kind);
  if (metric.percent < 0) return name + QStringLiteral(" —");
  // 버림 — 69.6% 를 "70%" 로 보이면서 ▲ 가 없는 일이 없게 levelOf 와 맞춘다.
  return name + QLatin1Char(' ') + QString::number(static_cast<int>(metric.percent)) + QLatin1Char('%');
}

QString badgeIconName(double percent) {
  if (percent < 0) return {};
  switch (levelOf(percent)) {
    case ResourceLevel::Danger: return QStringLiteral("diamond-fill");
    case ResourceLevel::Warn: return QStringLiteral("triangle-fill");
    case ResourceLevel::Normal: break;
  }
  return {};
}

QString badgeColorToken(double percent) {
  if (percent < 0) return QStringLiteral("tx4");
  switch (levelOf(percent)) {
    case ResourceLevel::Danger: return QStringLiteral("rec");
    case ResourceLevel::Warn: return QStringLiteral("ev");
    case ResourceLevel::Normal: break;
  }
  return QStringLiteral("tx2");
}

AppBar::AppBar(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("appBar"));
  // 일반 QWidget 은 QSS 배경(#appBar)을 그리지 않는다.
  setAttribute(Qt::WA_StyledBackground);
  setFixedHeight(metrics::kAppBar);
  auto* row = new QHBoxLayout(this);
  row->setContentsMargins(metrics::kSpaceSm, 0, metrics::kSpaceSm, 0);
  row->setSpacing(metrics::kSpaceXs);

  menu_ = new QMenu(this);
  menu_->setObjectName(QStringLiteral("mainMenu"));
  auto* menu_button = makeIconButton(this, QStringLiteral("mainMenuButton"), QStringLiteral("list"), QStringLiteral("메뉴"));
  menu_button->setMenu(menu_);
  menu_button->setPopupMode(QToolButton::InstantPopup);
  row->addWidget(menu_button);

  title_ = new QLabel(this);
  title_->setObjectName(QStringLiteral("appTitle"));
  // 굵기는 QSS 대신 글꼴로 준다 — QSS 의 font-weight · padding 은 QLabel 크기 계산에 들어가지 않아 제목 끝이 잘린다.
  title_->setFont(uiFont(metrics::kTextBody, QFont::DemiBold));
  title_->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
  row->addSpacing(metrics::kSpaceSm);
  row->addWidget(title_);
  setTitle(QString::fromUtf8(kProductName));
  row->addSpacing(metrics::kSpaceLg);

  // 작업 공간 세그먼트 — 누르면 요청만 내고, 실제 전환 뒤 setWorkspace 로 표시가 맞춰진다.
  workspaces_ = new QButtonGroup(this);
  workspaces_->setExclusive(true);
  for (Workspace w : kWorkspaces) {
    auto* b = makeButton(this, QStringLiteral("ws_") + workspaceId(w), workspaceName(w));
    b->setCheckable(true);
    workspaces_->addButton(b, static_cast<int>(w));
    row->addWidget(b);
  }
  workspaces_->button(static_cast<int>(Workspace::Live))->setChecked(true);
  connect(workspaces_, &QButtonGroup::idClicked, this,
          [this](int id) { emit workspaceRequested(static_cast<Workspace>(id)); });

  row->addStretch(1);
  // 단축키는 버튼 글자가 아니라 툴팁에 쓴다.
  auto* palette_button = makeButton(this, QStringLiteral("paletteButton"), QStringLiteral("명령 검색"),
                                    QStringLiteral("동작 · 카메라 · 탭 검색 (Ctrl+K)"));
  setButtonIcon(palette_button, themedIcon(QStringLiteral("magnifying-glass")));
  connect(palette_button, &QToolButton::clicked, this, &AppBar::paletteRequested);
  row->addWidget(palette_button);
  row->addStretch(1);

  for (ResourceKind kind : kKinds) {
    auto* b = makeButton(this, QStringLiteral("badge") + kindId(kind), {});
    badges_[kind] = b;
    connect(b, &QToolButton::clicked, this, [this, kind] { showDetail(kind); });
    row->addWidget(b);
  }

  scopes_ = new QButtonGroup(this);
  scopes_->setExclusive(true);
  for (ResourceScope scope : {ResourceScope::ThisPc, ResourceScope::Server}) {
    auto* b = makeButton(this, scope == ResourceScope::ThisPc ? QStringLiteral("scopeThisPc") : QStringLiteral("scopeServer"),
                         scopeName(scope), QStringLiteral("리소스 배지 범위"));
    b->setCheckable(true);
    scopes_->addButton(b, static_cast<int>(scope));
    row->addWidget(b);
  }
  scopes_->button(static_cast<int>(scope_))->setChecked(true);
  connect(scopes_, &QButtonGroup::idClicked, this, [this](int id) { setScope(static_cast<ResourceScope>(id)); });

  theme_button_ = makeIconButton(this, QStringLiteral("themeToggle"), QStringLiteral("sun"), {});
  connect(theme_button_, &QToolButton::clicked, this, [] { ThemeManager::instance().toggle(); });
  row->addWidget(theme_button_);

  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
    refreshBadges();
    refreshThemeButton();
  });
  refreshBadges();
  refreshThemeButton();
}

void AppBar::setTitle(const QString& title) {
  title_->setText(title);
  // 바가 좁아도 제목(제품 이름 — 사용자)은 줄이지 않는다 — 가운데 빈 칸이 먼저 줄어든다.
  title_->setMinimumWidth(title_->fontMetrics().horizontalAdvance(title));
}

void AppBar::setWorkspace(Workspace w) {
  // setChecked 는 idClicked 를 내지 않는다.
  workspaces_->button(static_cast<int>(w))->setChecked(true);
}

void AppBar::setResources(const ResourceSnapshot& snapshot) {
  last_[snapshot.scope] = snapshot;
  if (snapshot.scope == scope_) refreshBadges();
}

void AppBar::setScope(ResourceScope scope) {
  if (scope == scope_) return;
  scope_ = scope;
  scopes_->button(static_cast<int>(scope))->setChecked(true);
  refreshBadges();
  emit resourceScopeChanged(scope);
}

ResourceMetric AppBar::metric(ResourceKind kind) const {
  if (auto it = last_.find(scope_); it != last_.end())
    for (const auto& m : it->second.metrics)
      if (m.kind == kind) return m;
  ResourceMetric none;
  none.kind = kind;
  return none;
}

void AppBar::refreshBadges() {
  const auto& theme = ThemeManager::instance();
  for (auto& [kind, badge] : badges_) {
    const ResourceMetric m = metric(kind);
    badge->setText(badgeText(m));
    badge->setToolTip(m.detail.isEmpty() ? resourceName(kind) + QStringLiteral(" · ") + scopeName(scope_) : m.detail);
    // 색만으로 구분하지 않는다 — 주의(삼각형) · 위험(마름모) 아이콘과 접근 이름의 글자를 함께 바꾼다.
    const QColor color = theme.color(badgeColorToken(m.percent));
    const QString icon = badgeIconName(m.percent);
    setButtonIcon(badge, icon.isEmpty() ? QIcon() : colorIcon(icon, color));
    const ResourceLevel level = m.percent < 0 ? ResourceLevel::Normal : levelOf(m.percent);
    badge->setAccessibleName(badgeText(m) + (level == ResourceLevel::Danger ? QStringLiteral(" 위험")
                                             : level == ResourceLevel::Warn ? QStringLiteral(" 주의")
                                                                            : QString()));
    badge->setStyleSheet(QStringLiteral("color: %1;").arg(color.name()));
  }
  if (popup_ && popup_->isVisible()) fillPopup();
}

void AppBar::refreshThemeButton() {
  const bool dark = ThemeManager::instance().theme() == Theme::Dark;
  theme_button_->setIcon(themedIcon(dark ? QStringLiteral("sun") : QStringLiteral("moon")));
  theme_button_->setToolTip(dark ? QStringLiteral("라이트 테마로 전환") : QStringLiteral("다크 테마로 전환"));
  theme_button_->setAccessibleName(theme_button_->toolTip());
}

void AppBar::showDetail(ResourceKind kind) {
  popup_kind_ = kind;
  if (!popup_) {
    popup_ = new QFrame(this, Qt::Popup);
    popup_->setObjectName(QStringLiteral("resourcePopup"));
    auto* box = new QVBoxLayout(popup_);
    box->setContentsMargins(10, 8, 10, 8);
    auto* title = new QLabel(popup_);
    title->setObjectName(QStringLiteral("popupTitle"));
    auto* detail = new QLabel(popup_);
    detail->setObjectName(QStringLiteral("popupDetail"));
    detail->setWordWrap(true);
    auto* table = new QTableWidget(0, 2, popup_);
    table->setObjectName(QStringLiteral("popupTable"));
    table->setHorizontalHeaderLabels({QStringLiteral("항목"), QStringLiteral("값")});
    table->verticalHeader()->hide();
    table->horizontalHeader()->setStretchLastSection(true);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->setAlternatingRowColors(true);
    table->setMinimumWidth(280);
    box->addWidget(title);
    box->addWidget(detail);
    box->addWidget(table);
  }
  fillPopup();
  QToolButton* badge = badges_.at(kind);
  popup_->adjustSize();
  popup_->move(badge->mapToGlobal(QPoint(0, badge->height())));
  popup_->show();
}

void AppBar::fillPopup() {
  const ResourceMetric m = metric(popup_kind_);
  popup_->findChild<QLabel*>(QStringLiteral("popupTitle"))->setText(badgeText(m) + QStringLiteral(" · ") + scopeName(scope_));
  auto* detail = popup_->findChild<QLabel*>(QStringLiteral("popupDetail"));
  detail->setText(m.percent < 0 && m.detail.isEmpty() ? QStringLiteral("측정할 수 없음") : m.detail);
  detail->setVisible(!detail->text().isEmpty());
  auto* table = popup_->findChild<QTableWidget*>(QStringLiteral("popupTable"));
  table->setRowCount(static_cast<int>(m.items.size()));
  for (int r = 0; r < table->rowCount(); ++r) {
    table->setItem(r, 0, new QTableWidgetItem(m.items[r].first));
    table->setItem(r, 1, new QTableWidgetItem(m.items[r].second));
  }
  table->setVisible(!m.items.isEmpty());
}

}  // namespace nvr::client::ui
