#include "ui/app_bar.h"

#include <algorithm>
#include <utility>

#include <QButtonGroup>
#include <QEnterEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include "actions/action_registry.h"
#include "common/product.h"
#include "ui/icons.h"
#include "ui/metrics.h"
#include "ui/popup_frame.h"
#include "ui/theme.h"

namespace nvr::client::ui {

namespace {

constexpr ResourceKind kKinds[] = {ResourceKind::Cpu, ResourceKind::Gpu, ResourceKind::Ram, ResourceKind::Disk,
                                   ResourceKind::Net};
// 캔버스 · 설계 문서의 작업 공간 4개. 진단은 '보기' 메뉴(workspace.diagnostics)로 가므로 버튼은 숨긴다.
constexpr Workspace kWorkspaces[] = {Workspace::Live, Workspace::Playback, Workspace::Events, Workspace::Settings,
                                     Workspace::Diagnostics};
// 아랫줄 메뉴 — screens::ScreenHost::menuNames() 와 같은 순서(조립이 그 이름으로 mainMenu() 에 하위 메뉴를 단다).
// 두 번째 칸은 Alt 니모닉 글자 — 버튼 글자 "파일(&F)" 로 F 에 밑줄이 보이고 Alt+F 로 연다.
const struct {
  const char* name;
  char mnemonic;
} kMenuNames[] = {{"파일", 'F'}, {"보기", 'V'}, {"카메라", 'C'}, {"재생", 'P'}, {"이벤트", 'E'},
                  {"도구", 'T'}, {"관리", 'A'}, {"창", 'W'}, {"도움말", 'H'}};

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
  // 키보드로 닿되(F6 · Tab — 디자인 시스템 P6) 마우스로 눌러도 그리드의 포커스를 빼앗지 않는다
  b->setFocusPolicy(Qt::TabFocus);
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

// 글자 버튼의 폭을 캔버스처럼 '글자 + 좌우 안쪽 여백' 으로 고정한다. QToolButton 의 sizeHint 는 글자 양옆에 빈칸 폭을
// 더하고 스타일 여백을 또 더해 캔버스보다 20px 쯤 넓어진다. font 는 가장 굵은 상태(켜짐 600)로 재서 눌러도 폭이 같다.
void fitTextWidth(QToolButton* b, const QFont& font, int pad_x) {
  // 니모닉 '&' 도 넣고 잰다 — '&' 는 그려지지 않지만 QToolButton 이 글자를 줄일지(ElideMiddle) 볼 때 '&' 까지 재므로, 빼고 재면
  // "파…)" 로 줄어 그려진다(헤디드 확인). + 테두리 1px × 2 + 반올림 여유
  b->setFixedWidth(QFontMetrics(font).horizontalAdvance(b->text()) + 2 * pad_x + 2 + metrics::kSpace2xs);
}

// 세그먼트 틀(테두리 ln2 · 모서리 6 · 안쪽 2) — 안의 버튼은 켜지면 acb 바탕 · act 글자(QSS)
QFrame* makeSegment(QWidget* parent, const QString& name) {
  auto* f = new QFrame(parent);
  f->setObjectName(name);
  auto* box = new QHBoxLayout(f);
  box->setContentsMargins(metrics::kSpace2xs, metrics::kSpace2xs, metrics::kSpace2xs, metrics::kSpace2xs);
  box->setSpacing(metrics::kSpace2xs);
  return f;
}

// 펼친 메뉴의 한 줄 = [아이콘] [이름] …… [단축키] — mainMenu() 의 하위 메뉴를 대리 항목으로 옮겨 QMenu 기본 그리기에 맡긴다.
// 대리를 쓰는 까닭: 두 범위가 같은 키를 써서 레지스트리가 단축키를 떼어도(ActionRegistry::setActiveScopes) 메뉴에는 지금 키를
// 보여야 하는데, QMenu 는 QAction::shortcut 만 읽는다. 공용 QAction 의 글자에 탭 + 키를 붙이면 명령 팔레트 · 툴팁에도 번지므로
// 대리 항목의 글자에만 붙인다(QMenu 는 글자의 탭 뒤를 단축키 칸에 오른쪽 맞춰 그리고 그 폭도 잰다). 펼칠 때마다 다시 만들어
// 사용자 키 변경(keysChanged) · 범위 밖 흐림(enabled) · 체크 상태가 바로 보인다.
void mirrorMenu(QMenu* to, const QMenu* from) {
  for (QAction* src : from->actions()) {
    if (src->isSeparator()) {
      to->addSeparator();  // 앞뒤가 비면 QMenu 가 접는다(separatorsCollapsible)
      continue;
    }
    if (!src->isVisible()) continue;
    if (QMenu* sub = src->menu()) {
      QMenu* copy = to->addMenu(src->icon(), sub->title());
      copy->setObjectName(sub->objectName());
      mirrorMenu(copy, sub);
      continue;
    }
    const QVariant key_v = src->property(actions::kMenuKeyProperty);
    const QKeySequence key = key_v.isValid() ? key_v.value<QKeySequence>() : src->shortcut();
    auto* a = new QAction(src->icon(), src->text(), to);
    if (!key.isEmpty()) a->setText(src->text() + QLatin1Char('	') + key.toString(QKeySequence::NativeText));
    a->setObjectName(src->objectName());
    a->setEnabled(src->isEnabled());
    a->setCheckable(src->isCheckable());
    a->setChecked(src->isChecked());
    a->setToolTip(src->toolTip());
    QObject::connect(a, &QAction::triggered, src, [src] { src->trigger(); });
    to->addAction(a);
  }
}

// 리소스 배지(캔버스): 테두리 알약 안에 수준 점 · 이름(tx3) · 값(고정폭 500 tx) · 주의 ▲/위험 ◆ 아이콘.
// 주의 · 위험이면 바탕 · 테두리가 wb/wl · bb/bl. 글(text) · 아이콘(icon) · 색(styleSheet 의 color)은 AppBar 가 정한다 —
// 그리기만 여기서 한다(색만으로 구분하지 않게 점 · 아이콘 · 글자를 함께).
class ResourceBadge : public QToolButton {
 public:
  using QToolButton::QToolButton;
  void setPercent(double percent) {
    percent_ = percent;
    updateGeometry();
    update();
  }
  QSize sizeHint() const override {
    const auto [key, value] = parts();
    int w = metrics::kSpaceMd + kDot + metrics::kSpaceXs + QFontMetrics(keyFont()).horizontalAdvance(key) +
            metrics::kSpaceXs + QFontMetrics(valueFont()).horizontalAdvance(value) + metrics::kSpaceMd;
    if (!icon().isNull()) w += metrics::kSpaceXs + metrics::kIconXs;
    return {w, metrics::kControlSmall};
  }
  QSize minimumSizeHint() const override { return sizeHint(); }

 protected:
  void paintEvent(QPaintEvent*) override {
    const auto& tm = ThemeManager::instance();
    const bool known = percent_ >= 0;
    const ResourceLevel level = known ? levelOf(percent_) : ResourceLevel::Normal;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor border = tm.color(level == ResourceLevel::Danger ? u"bl" : level == ResourceLevel::Warn ? u"wl" : u"ln2");
    QColor fill = tm.color(level == ResourceLevel::Danger ? u"bb" : level == ResourceLevel::Warn ? u"wb" : u"rs");
    if (level == ResourceLevel::Normal && !underMouse()) fill = Qt::transparent;
    p.setPen(QPen(border, 1));
    p.setBrush(fill);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), metrics::kRadiusMd, metrics::kRadiusMd);

    const auto [key, value] = parts();
    const int cy = height() / 2;
    int x = metrics::kSpaceMd;
    p.setPen(Qt::NoPen);
    p.setBrush(tm.color(badgeDotToken(percent_)));
    p.drawEllipse(QRectF(x, cy - kDot / 2.0, kDot, kDot));
    x += kDot + metrics::kSpaceXs;
    p.setFont(keyFont());
    p.setPen(tm.color(u"tx3"));
    const int kw = p.fontMetrics().horizontalAdvance(key);
    p.drawText(QRect(x, 0, kw, height()), Qt::AlignLeft | Qt::AlignVCenter, key);
    x += kw + metrics::kSpaceXs;
    p.setFont(valueFont());
    p.setPen(tm.color(known ? u"tx" : u"tx4"));
    const int vw = p.fontMetrics().horizontalAdvance(value);
    p.drawText(QRect(x, 0, vw, height()), Qt::AlignLeft | Qt::AlignVCenter, value);
    x += vw + metrics::kSpaceXs;
    if (!icon().isNull())
      icon().paint(&p, QRect(x, cy - metrics::kIconXs / 2, metrics::kIconXs, metrics::kIconXs));
  }
  void enterEvent(QEnterEvent* e) override {
    QToolButton::enterEvent(e);
    update();
  }
  void leaveEvent(QEvent* e) override {
    QToolButton::leaveEvent(e);
    update();
  }

 private:
  static constexpr int kDot = 6;
  static QFont keyFont() { return uiFont(metrics::kTextSm); }
  static QFont valueFont() {
    QFont f = monoFont(metrics::kTextSm, QFont::Medium);
    setTabularNumbers(f);
    return f;
  }
  // "CPU 45%" → ("CPU", "45%")
  std::pair<QString, QString> parts() const {
    const QString t = text();
    const qsizetype sp = t.indexOf(QLatin1Char(' '));
    return sp < 0 ? std::pair{t, QString()} : std::pair{t.left(sp), t.mid(sp + 1)};
  }

  double percent_ = -1;
};

// 리소스 팝업의 사용률 막대(높이 8 · rs 바탕 · 정상 ac / 주의 ev / 위험 rec)
class MeterBar : public QWidget {
 public:
  using QWidget::QWidget;
  void setPercent(double percent) {
    percent_ = percent;
    update();
  }
  QSize sizeHint() const override { return {metrics::kSpace3xl * 4, metrics::kSpaceMd}; }

 protected:
  void paintEvent(QPaintEvent*) override {
    const auto& tm = ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r(0, (height() - metrics::kSpaceMd) / 2.0, width(), metrics::kSpaceMd);
    p.setPen(Qt::NoPen);
    p.setBrush(tm.color(u"rs"));
    p.drawRoundedRect(r, metrics::kRadiusSm, metrics::kRadiusSm);
    if (percent_ <= 0) return;
    const ResourceLevel level = levelOf(percent_);
    p.setBrush(tm.color(level == ResourceLevel::Danger ? u"rec" : level == ResourceLevel::Warn ? u"ev" : u"ac"));
    p.drawRoundedRect(QRectF(r.left(), r.top(), r.width() * std::min(percent_, 100.0) / 100.0, r.height()),
                      metrics::kRadiusSm, metrics::kRadiusSm);
  }

 private:
  double percent_ = -1;
};

}  // namespace

QString badgeText(const ResourceMetric& metric) {
  const QString name = resourceName(metric.kind);
  // 짧은 값(NET 처리량 "312M" — 캔버스)이 있으면 % 대신 그것. 수준(▲ · ◆)은 percent 로 정한다.
  if (!metric.value.isEmpty()) return name + QLatin1Char(' ') + metric.value;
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

QString badgeDotToken(double percent) {
  if (percent < 0) return QStringLiteral("tx4");
  switch (levelOf(percent)) {
    case ResourceLevel::Danger: return QStringLiteral("rec");
    case ResourceLevel::Warn: return QStringLiteral("ev");
    case ResourceLevel::Normal: break;
  }
  return QStringLiteral("ok");
}

AppBar::AppBar(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("appBar"));
  // 일반 QWidget 은 QSS 배경(#appBar)을 그리지 않는다.
  setAttribute(Qt::WA_StyledBackground);
  setFixedHeight(metrics::kAppBar + metrics::kMenuBar);
  auto* rows = new QVBoxLayout(this);
  rows->setContentsMargins(0, 0, 0, 0);
  rows->setSpacing(0);

  // ---------------------------------------------------------------- 윗줄
  auto* top = new QWidget(this);
  top->setObjectName(QStringLiteral("appBarTop"));
  top->setAttribute(Qt::WA_StyledBackground);
  top->setFixedHeight(metrics::kAppBar);
  rows->addWidget(top);
  auto* row = new QHBoxLayout(top);
  row->setContentsMargins(metrics::kSpaceLg, 0, metrics::kSpaceMd, 0);
  row->setSpacing(metrics::kSpaceMd);

  menu_ = new QMenu(this);
  menu_->setObjectName(QStringLiteral("mainMenu"));
  // 메뉴는 아랫줄 메뉴 막대로 보인다 — 이전 한 줄 판의 메뉴 버튼은 부르는 쪽 · 시험을 위해 남기고 숨긴다.
  auto* menu_button = makeIconButton(top, QStringLiteral("mainMenuButton"), QStringLiteral("list"), QStringLiteral("메뉴"));
  menu_button->setMenu(menu_);
  menu_button->setPopupMode(QToolButton::InstantPopup);
  menu_button->hide();

  auto* logo = new QFrame(top);
  logo->setObjectName(QStringLiteral("appLogo"));
  logo->setFixedSize(metrics::kLogo, metrics::kLogo);
  row->addWidget(logo);
  title_ = new QLabel(top);
  title_->setObjectName(QStringLiteral("appTitle"));
  // 굵기는 QSS 대신 글꼴로 준다 — QSS 의 font-weight · padding 은 QLabel 크기 계산에 들어가지 않아 제목 끝이 잘린다.
  title_->setFont(uiFontF(metrics::kTextAppTitle, QFont::DemiBold));  // 캔버스 <b> 13.5
  title_->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
  row->addWidget(title_);
  setTitle(QString::fromUtf8(kProductName));
  crumb_ = new QLabel(top);
  crumb_->setObjectName(QStringLiteral("appCrumb"));
  crumb_->setTextFormat(Qt::PlainText);  // 사이트 이름(서버 설정) — 서버 · 사용자 글은 PlainText
  crumb_->setFont(uiFont(metrics::kTextSm));
  crumb_->hide();
  row->addWidget(crumb_);
  row->addStretch(1);

  // 명령 검색은 캔버스 AppBar 에 없다(Ctrl+K · 보기 메뉴 · 라이브 화면의 검색 줄) — 부르는 쪽 · 시험을 위해 남기고 숨긴다.
  // 단축키는 버튼 글자가 아니라 툴팁에 쓴다.
  auto* palette_button = makeButton(top, QStringLiteral("paletteButton"), QStringLiteral("명령 검색"),
                                    QStringLiteral("동작 · 카메라 · 탭 검색 (Ctrl+K)"));
  setButtonIcon(palette_button, themedIcon(QStringLiteral("magnifying-glass")));
  connect(palette_button, &QToolButton::clicked, this, &AppBar::paletteRequested);
  palette_button->hide();

  // 범위 "이 PC ⇄" — 누르면 다른 범위로. 두 범위를 나란히 고르는 세그먼트는 리소스 팝업 안에 있다.
  scope_toggle_ = makeButton(top, QStringLiteral("scopeToggle"), {}, QStringLiteral("리소스 배지 범위 바꾸기"));
  scope_toggle_->setFixedHeight(metrics::kControlSmall);
  scope_toggle_->setFont(uiFontF(metrics::kTextBarNote));  // 캔버스 11.5(QSS t-bar-note 와 같은 값)
  scope_toggle_->setAccessibleName(scope_toggle_->toolTip());
  connect(scope_toggle_, &QToolButton::clicked, this, [this] {
    setScope(scope_ == ResourceScope::ThisPc ? ResourceScope::Server : ResourceScope::ThisPc);
  });
  row->addWidget(scope_toggle_);

  for (ResourceKind kind : kKinds) {
    auto* b = new ResourceBadge(top);
    b->setObjectName(QStringLiteral("badge") + kindId(kind));
    b->setFocusPolicy(Qt::TabFocus);
    b->setFixedHeight(metrics::kControlSmall);
    badges_[kind] = b;
    connect(b, &QToolButton::clicked, this, [this, kind] { showDetail(kind); });
    row->addWidget(b);
  }

  auto* sep = new QFrame(top);
  sep->setObjectName(QStringLiteral("appSeparator"));
  sep->setFixedSize(1, metrics::kBadge);
  row->addSpacing(metrics::kSpaceXs);
  row->addWidget(sep);
  row->addSpacing(metrics::kSpaceXs);

  // 테마 세그먼트(다크 · 라이트) — 지금 테마가 켜져 보인다
  auto* theme_seg = makeSegment(top, QStringLiteral("themeSegment"));
  const QSize seg_button(metrics::kIcon + 2 * metrics::kSpaceMd + metrics::kSpace2xs, metrics::kControlSmall);
  theme_dark_ = makeIconButton(theme_seg, QStringLiteral("themeDark"), QStringLiteral("moon"), QStringLiteral("다크 테마"));
  theme_light_ = makeIconButton(theme_seg, QStringLiteral("themeLight"), QStringLiteral("sun"), QStringLiteral("라이트 테마"));
  for (QToolButton* b : {theme_dark_, theme_light_}) {
    b->setCheckable(true);
    b->setFixedSize(seg_button);
    theme_seg->layout()->addWidget(b);
  }
  connect(theme_dark_, &QToolButton::clicked, this, [] { ThemeManager::instance().setTheme(Theme::Dark); });
  connect(theme_light_, &QToolButton::clicked, this, [] { ThemeManager::instance().setTheme(Theme::Light); });
  // 틀은 버튼 높이만큼(캔버스 30) — 줄 높이(40)로 늘어나지 않게 가운데에 둔다
  row->addWidget(theme_seg, 0, Qt::AlignVCenter);
  // 한 버튼으로 바꾸던 이전 판 — 부르는 쪽 · 시험을 위해 남기고 숨긴다
  theme_button_ = makeIconButton(top, QStringLiteral("themeToggle"), QStringLiteral("sun"), {});
  connect(theme_button_, &QToolButton::clicked, this, [] { ThemeManager::instance().toggle(); });
  theme_button_->hide();

  user_menu_ = new QMenu(this);
  user_menu_->setObjectName(QStringLiteral("userMenu"));
  user_button_ = makeButton(top, QStringLiteral("userMenuButton"), {}, QStringLiteral("사용자 메뉴"));
  user_button_->setIcon(themedIcon(QStringLiteral("caret-down")));
  user_button_->setIconSize(QSize(metrics::kIconXs, metrics::kIconXs));
  user_button_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  user_button_->setLayoutDirection(Qt::RightToLeft);  // "이름 ▾" — 아이콘을 글자 뒤로
  user_button_->setFixedHeight(metrics::kControlSmall);
  user_button_->setFont(uiFontF(metrics::kTextBar));  // 캔버스 12.5(QSS t-bar)
  user_button_->setMenu(user_menu_);
  user_button_->setPopupMode(QToolButton::InstantPopup);
  user_button_->hide();
  row->addWidget(user_button_);

  // ---------------------------------------------------------------- 아랫줄
  auto* bottom = new QWidget(this);
  bottom->setObjectName(QStringLiteral("appMenuRow"));
  bottom->setAttribute(Qt::WA_StyledBackground);
  bottom->setFixedHeight(metrics::kMenuBar);
  rows->addWidget(bottom);
  auto* mrow = new QHBoxLayout(bottom);
  mrow->setContentsMargins(metrics::kSpaceMd, 0, metrics::kSpaceMd, 0);
  mrow->setSpacing(metrics::kSpace2xs);
  for (const auto& [raw, mnemonic] : kMenuNames) {
    const QString name = QString::fromUtf8(raw);
    auto* b = makeButton(bottom, QStringLiteral("menuBar_") + name, QStringLiteral("%1(&%2)").arg(name, QChar::fromLatin1(mnemonic)));
    b->setFixedHeight(metrics::kControl);
    fitTextWidth(b, uiFont(metrics::kTextBody), metrics::kMenuItemPadX);
    auto* m = new QMenu(b);
    m->setObjectName(QStringLiteral("menuBarMenu_") + name);
    connect(m, &QMenu::aboutToShow, this, [this, m, name] { fillMenu(m, name); });
    b->setMenu(m);
    b->setPopupMode(QToolButton::InstantPopup);
    mrow->addWidget(b);
  }
  mrow->addStretch(1);

  // 작업 공간 세그먼트 — 누르면 요청만 내고, 실제 전환 뒤 setWorkspace 로 표시가 맞춰진다.
  auto* ws_seg = makeSegment(bottom, QStringLiteral("workspaceSegment"));
  ws_segment_ = ws_seg;
  workspaces_ = new QButtonGroup(this);
  workspaces_->setExclusive(true);
  for (Workspace w : kWorkspaces) {
    auto* b = makeButton(ws_seg, QStringLiteral("ws_") + workspaceId(w), workspaceName(w));
    b->setCheckable(true);
    b->setFixedHeight(metrics::kControlSmall - metrics::kSpace2xs);
    b->setFont(uiFontF(metrics::kTextBar));  // 캔버스 12.5(QSS t-bar)
    fitTextWidth(b, uiFontF(metrics::kTextBar, QFont::DemiBold), metrics::kButtonPadX);
    workspaces_->addButton(b, static_cast<int>(w));
    ws_seg->layout()->addWidget(b);
    if (w == Workspace::Diagnostics) b->hide();
  }
  workspaces_->button(static_cast<int>(Workspace::Live))->setChecked(true);
  connect(workspaces_, &QButtonGroup::idClicked, this,
          [this](int id) { emit workspaceRequested(static_cast<Workspace>(id)); });
  mrow->addWidget(ws_seg, 0, Qt::AlignVCenter);

  buildPopup();
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
    refreshBadges();
    refreshThemeButton();
  });
  setScope(scope_);
  refreshBadges();
  refreshThemeButton();
}

void AppBar::setTitle(const QString& title) {
  title_->setText(title);
  // 바가 좁아도 제목(제품 이름 — 사용자)은 줄이지 않는다 — 가운데 빈 칸이 먼저 줄어든다.
  title_->setMinimumWidth(title_->fontMetrics().horizontalAdvance(title));
}

void AppBar::setCrumb(const QString& crumb) {
  crumb_->setText(crumb);
  crumb_->setVisible(!crumb.isEmpty());
}

void AppBar::setUser(const QString& user) {
  user_button_->setText(user);
  user_button_->setAccessibleName(QStringLiteral("사용자 메뉴 — ") + user);
  user_button_->setVisible(!user.isEmpty());
}

void AppBar::setServerName(const QString& name) {
  auto* b = scopes_->button(static_cast<int>(ResourceScope::Server));
  b->setText(name.isEmpty() ? scopeName(ResourceScope::Server) : scopeName(ResourceScope::Server) + QLatin1Char(' ') + name);
}

void AppBar::setWorkspaceSegmentVisible(bool visible) { ws_segment_->setVisible(visible); }

void AppBar::setWorkspace(Workspace w) {
  // setChecked 는 idClicked 를 내지 않는다.
  workspaces_->button(static_cast<int>(w))->setChecked(true);
}

void AppBar::setResources(const ResourceSnapshot& snapshot) {
  last_[snapshot.scope] = snapshot;
  if (snapshot.scope == scope_) refreshBadges();
}

void AppBar::setScope(ResourceScope scope) {
  const bool changed = scope != scope_;
  scope_ = scope;
  scopes_->button(static_cast<int>(scope))->setChecked(true);
  scope_toggle_->setText(scopeName(scope) + QStringLiteral(" ⇄"));
  if (!changed) return;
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
    badge->setIcon(icon.isEmpty() ? QIcon() : colorIcon(icon, color));
    static_cast<ResourceBadge*>(badge)->setPercent(m.percent);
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
  theme_dark_->setChecked(dark);
  theme_light_->setChecked(!dark);
  theme_button_->setIcon(themedIcon(dark ? QStringLiteral("sun") : QStringLiteral("moon")));
  theme_button_->setToolTip(dark ? QStringLiteral("라이트 테마로 전환") : QStringLiteral("다크 테마로 전환"));
  theme_button_->setAccessibleName(theme_button_->toolTip());
}

void AppBar::fillMenu(QMenu* menu, const QString& name) {
  // 지난번 대리 항목 · 대리 하위 메뉴를 지운다(clear 는 하위 메뉴 위젯을 지우지 않는다)
  qDeleteAll(menu->findChildren<QMenu*>(Qt::FindDirectChildrenOnly));
  menu->clear();
  for (QAction* a : menu_->actions())
    if (QMenu* sub = a->menu(); sub && sub->title() == name) mirrorMenu(menu, sub);
  if (menu->isEmpty()) menu->addAction(QStringLiteral("항목 없음"))->setEnabled(false);
}

void AppBar::buildPopup() {
  // 캔버스의 리소스 팝업: 머리(리소스 · 범위 세그먼트 · 닫기) · 다섯 항목 막대 · 고른 배지의 상세 표 · 기준 안내.
  // 범위 세그먼트(scopeThisPc · scopeServer)가 여기 있으므로 처음부터 만들어 두고, 열기 전에는 resourcePopup() 이 nullptr.
  // 모서리 r-xl · 그림자 e2 밖은 투명, 바탕 pn · 테두리 ln3 · 그림자는 PopupFrame 이 그린다
  popup_ = new PopupFrame(this, metrics::kRadiusXl, Elevation::E2);
  popup_->setObjectName(QStringLiteral("resourcePopup"));
  popup_->setPanelWidth(metrics::kResourcePopupWidth);
  auto* box = new QVBoxLayout(popup_);
  // 캔버스 padding 14 · gap 10
  const int pad = metrics::kSpaceLg + metrics::kSpace2xs;
  box->setContentsMargins(pad, pad, pad, pad);
  box->setSpacing(metrics::kResourceGridGapX);

  auto* head = new QHBoxLayout;
  head->setSpacing(metrics::kSpaceMd);
  auto* name = new QLabel(QStringLiteral("리소스"), popup_);
  name->setObjectName(QStringLiteral("popupHead"));
  name->setFont(uiFont(metrics::kTextPopupHead, QFont::DemiBold));  // 캔버스 <b> 14
  head->addWidget(name);
  auto* seg = makeSegment(popup_, QStringLiteral("scopeSegment"));
  scopes_ = new QButtonGroup(this);
  scopes_->setExclusive(true);
  for (ResourceScope scope : {ResourceScope::ThisPc, ResourceScope::Server}) {
    auto* b = makeButton(seg, scope == ResourceScope::ThisPc ? QStringLiteral("scopeThisPc") : QStringLiteral("scopeServer"),
                         scopeName(scope), QStringLiteral("리소스 배지 범위"));
    b->setCheckable(true);
    b->setFixedHeight(metrics::kControlSmall - metrics::kSpace2xs);
    scopes_->addButton(b, static_cast<int>(scope));
    seg->layout()->addWidget(b);
  }
  connect(scopes_, &QButtonGroup::idClicked, this, [this](int id) { setScope(static_cast<ResourceScope>(id)); });
  head->addWidget(seg);
  head->addStretch(1);
  auto* close = makeIconButton(popup_, QStringLiteral("popupClose"), QStringLiteral("x"), QStringLiteral("닫기"));
  close->setFixedSize(metrics::kHelpClose, metrics::kHelpClose);
  connect(close, &QToolButton::clicked, popup_, &QWidget::close);
  head->addWidget(close);
  box->addLayout(head);

  // 항목마다 한 격자(캔버스 grid 44px | 1fr | 62px · gap 4px 10px): 이름(12.5 600) · 막대 · 값(고정폭 12.5 오른쪽) /
  // 아래 줄 설명(11.5 tx3, 2–3열)
  QFont mono = monoFont(metrics::kTextSm);
  mono.setPointSizeF(metrics::kTextBar * 72.0 / 96.0);
  setTabularNumbers(mono);
  for (ResourceKind kind : kKinds) {
    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(metrics::kResourceGridGapX);
    grid->setVerticalSpacing(metrics::kSpaceXs);
    grid->setColumnMinimumWidth(0, metrics::kResourceKeyWidth);
    grid->setColumnMinimumWidth(2, metrics::kResourceValueWidth);
    grid->setColumnStretch(1, 1);
    auto* key = new QLabel(resourceName(kind), popup_);
    key->setFont(uiFontF(metrics::kTextBar, QFont::DemiBold));
    key->setFixedWidth(metrics::kResourceKeyWidth);
    auto* bar = new MeterBar(popup_);
    bar->setObjectName(QStringLiteral("popupBar") + kindId(kind));
    auto* value = new QLabel(popup_);
    value->setObjectName(QStringLiteral("popupValue") + kindId(kind));
    value->setFont(mono);
    value->setFixedWidth(metrics::kResourceValueWidth);
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto* detail = new QLabel(popup_);
    detail->setObjectName(QStringLiteral("popupNote") + kindId(kind));
    detail->setProperty("note", true);
    detail->setFont(uiFontF(metrics::kTextBarNote));
    detail->setWordWrap(true);
    grid->addWidget(key, 0, 0);
    grid->addWidget(bar, 0, 1);
    grid->addWidget(value, 0, 2);
    grid->addWidget(detail, 1, 1, 1, 2);
    box->addLayout(grid);
  }

  // 고른 배지의 항목 표(설계 문서 C-AppBar 배지 "누르면 상세 — 코어 · 디코더 세션 …") — 측정값이 항목(items)을 줄 때만 보인다.
  auto* title = new QLabel(popup_);
  title->setObjectName(QStringLiteral("popupTitle"));
  auto* table = new QTableWidget(0, 2, popup_);
  table->setObjectName(QStringLiteral("popupTable"));
  table->setHorizontalHeaderLabels({QStringLiteral("항목"), QStringLiteral("값")});
  table->verticalHeader()->hide();
  table->horizontalHeader()->setStretchLastSection(true);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setSelectionMode(QAbstractItemView::NoSelection);
  box->addWidget(title);
  box->addWidget(table);

  // 기준 안내(11.5 tx3) — 위 구분선 ln · 안쪽 8(캔버스)
  auto* note = new QLabel(QStringLiteral("70% 이상 주의(▲) · 90% 이상 위험(◆). 5초마다 갱신."), popup_);
  note->setObjectName(QStringLiteral("popupNote"));
  note->setProperty("note", true);
  note->setFont(uiFontF(metrics::kTextBarNote));
  box->addWidget(note);
}

void AppBar::showDetail(ResourceKind kind) {
  popup_kind_ = kind;
  popup_shown_ = true;
  fillPopup();
  popup_->adjustSize();
  // 캔버스처럼 판을 바 오른쪽 끝 10px 안, 윗줄 아래 4px 에 연다(right: 10 · top: 44)
  const int inset = metrics::kSpaceMd + metrics::kSpace2xs;
  popup_->movePanelTo(mapToGlobal(QPoint(width() - popup_->panelRect().width() - inset, metrics::kAppBar + metrics::kSpaceXs)));
  popup_->show();
}

void AppBar::fillPopup() {
  for (ResourceKind kind : kKinds) {
    const ResourceMetric m = metric(kind);
    static_cast<MeterBar*>(popup_->findChild<QWidget*>(QStringLiteral("popupBar") + kindId(kind)))->setPercent(m.percent);
    popup_->findChild<QLabel*>(QStringLiteral("popupValue") + kindId(kind))
        ->setText(m.percent < 0 && m.value.isEmpty() ? QStringLiteral("—") : badgeText(m).section(QLatin1Char(' '), 1));
    auto* note = popup_->findChild<QLabel*>(QStringLiteral("popupNote") + kindId(kind));
    // 값도 설명도 없으면 왜 비었는지 적는다
    note->setText(m.detail.isEmpty() && m.percent < 0 && m.value.isEmpty() ? QStringLiteral("측정할 수 없음") : m.detail);
    note->setVisible(!note->text().isEmpty());
  }
  const ResourceMetric m = metric(popup_kind_);
  auto* title = popup_->findChild<QLabel*>(QStringLiteral("popupTitle"));
  title->setText(badgeText(m) + QStringLiteral(" · ") + scopeName(scope_));
  title->setVisible(!m.items.isEmpty());
  auto* table = popup_->findChild<QTableWidget*>(QStringLiteral("popupTable"));
  table->setRowCount(static_cast<int>(m.items.size()));
  for (int r = 0; r < table->rowCount(); ++r) {
    table->setItem(r, 0, new QTableWidgetItem(m.items[r].first));
    table->setItem(r, 1, new QTableWidgetItem(m.items[r].second));
  }
  table->setVisible(!m.items.isEmpty());
  popup_->adjustSize();
}

}  // namespace nvr::client::ui
