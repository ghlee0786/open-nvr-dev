#include "screens/shortcuts/shortcut_help.h"

#include <algorithm>

#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include "actions/action_registry.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::shortcuts {

namespace m = ui::metrics;
using actions::Scope;

namespace {

constexpr int kColumns = 3;  // 범위 묶음을 세 단으로 — 1280 폭에서 스크롤 없이 대부분 보이게
constexpr int kCardWidth = 960;

Scope scopeOf(const QString& name) {
  for (const Scope s : {Scope::Global, Scope::Grid, Scope::Live, Scope::Playback, Scope::Ptz, Scope::Alarm, Scope::GridEdit, Scope::Settings})
    if (actions::scopeName(s) == name) return s;
  return Scope::Global;
}

}  // namespace

ShortcutHelp::ShortcutHelp(actions::ActionRegistry* registry, QWidget* parent) : QWidget(parent), registry_(registry) {
  setObjectName(QStringLiteral("shortcutHelp"));
  setFocusPolicy(Qt::StrongFocus);
  ui::kit::setThemedStyle(this, QStringLiteral("#shortcutHelpCard { background: {{pn}}; border: 1px solid {{ln3}}; border-radius: %1px; }"
                                               " QLabel[kbd=\"true\"] { border: 1px solid {{ln3}}; border-radius: %2px; background: {{bg}};"
                                               "   color: {{tx2}}; padding: 0 %3px; }"
                                               " QLabel[off=\"true\"] { color: {{tx4}}; }"
                                               " QLabel[head=\"true\"] { color: {{tx}}; }")
                                    .arg(m::kRadiusLg)
                                    .arg(m::kRadiusSm)
                                    .arg(m::kSpaceSm));
  card_ = new QFrame(this);
  card_->setObjectName(QStringLiteral("shortcutHelpCard"));
  auto* box = new QVBoxLayout(card_);
  box->setContentsMargins(m::kSpaceXl, m::kSpaceLg, m::kSpaceXl, m::kSpaceLg);
  box->setSpacing(m::kSpaceMd);
  auto* head = new QHBoxLayout;
  auto* title = new QLabel(QStringLiteral("단축키 도움말"), card_);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  head->addWidget(title);
  head->addStretch(1);
  auto* edit = ui::kit::ghostButton(QStringLiteral("단축키 바꾸기…"), card_);
  edit->setObjectName(QStringLiteral("shortcutHelpEdit"));
  connect(edit, &QPushButton::clicked, this, [this] {
    hide();
    emit editRequested();
  });
  head->addWidget(edit);
  auto* close = ui::kit::secondaryButton(QStringLiteral("닫기"), card_);
  close->setObjectName(QStringLiteral("shortcutHelpClose"));
  close->setToolTip(QStringLiteral("닫기 (Esc)"));
  connect(close, &QPushButton::clicked, this, &QWidget::hide);
  head->addWidget(close);
  box->addLayout(head);

  auto* scroll = new QScrollArea(card_);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidgetResizable(true);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);  // 세 단을 카드 폭에 맞춘다(긴 이름은 줄바꿈)
  auto* body = new QWidget(scroll);
  body->setObjectName(QStringLiteral("shortcutHelpBody"));
  grid_ = new QGridLayout(body);
  grid_->setContentsMargins(0, 0, 0, 0);
  grid_->setHorizontalSpacing(m::kSpaceXl);
  grid_->setVerticalSpacing(m::kSpaceLg);
  scroll->setWidget(body);
  box->addWidget(scroll, 1);

  parent->installEventFilter(this);
  hide();
}

void ShortcutHelp::toggle() {
  if (isVisible())
    hide();
  else
    open();
}

void ShortcutHelp::open() {
  fill();
  setGeometry(parentWidget()->rect());
  const int w = std::min(kCardWidth, width() - 2 * m::kSpaceXl);
  const int h = std::max(200, height() - 2 * m::kSpaceXl * 3);
  card_->setGeometry((width() - w) / 2, (height() - h) / 2, w, h);
  show();
  raise();
  setFocus();
}

void ShortcutHelp::fill() {
  while (QLayoutItem* it = grid_->takeAt(0)) {
    delete it->widget();
    delete it;
  }
  if (!registry_) return;
  const QSet<Scope> active = registry_->activeScopes();
  int i = 0;
  for (const auto& [scope, defs] : registry_->groupedByScope()) {
    const Scope s = scopeOf(scope);
    const bool on = s == Scope::Global || active.contains(s);
    auto* group = new QWidget;
    group->setObjectName(QStringLiteral("shortcutHelp-") + scope);
    auto* rows = new QGridLayout(group);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setHorizontalSpacing(m::kSpaceMd);
    rows->setVerticalSpacing(m::kSpaceXs);
    auto* h = new QLabel(on ? scope : scope + QStringLiteral(" · 지금 쓸 수 없음"), group);
    h->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
    h->setProperty(on ? "head" : "off", true);
    rows->addWidget(h, 0, 0, 1, 2);
    int r = 1;
    for (const actions::ActionDef& d : defs) {
      const QKeySequence key = registry_->key(d.id);
      if (key.isEmpty()) continue;  // 키 없는 동작은 도움말에 늘어놓지 않는다(팔레트 · 단축키 설정에서 본다)
      auto* name = new QLabel(d.name, group);
      name->setFont(ui::uiFont(m::kTextSm));
      name->setWordWrap(true);
      if (!on) name->setProperty("off", true);
      auto* k = new QLabel(key.toString(QKeySequence::NativeText), group);
      QFont mono = ui::uiFont(m::kTextXs);
      mono.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
      k->setFont(mono);
      k->setProperty("kbd", true);
      rows->addWidget(name, r, 0);
      rows->addWidget(k, r, 1, Qt::AlignRight | Qt::AlignTop);
      ++r;
    }
    rows->setColumnStretch(0, 1);
    rows->setRowStretch(r, 1);
    grid_->addWidget(group, i / kColumns, i % kColumns, Qt::AlignTop);
    ++i;
  }
  for (int c = 0; c < kColumns; ++c) grid_->setColumnStretch(c, 1);
}

bool ShortcutHelp::eventFilter(QObject* watched, QEvent* event) {
  if (watched == parentWidget() && event->type() == QEvent::Resize && isVisible()) open();
  return QWidget::eventFilter(watched, event);
}

void ShortcutHelp::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Escape) {
    hide();
    return;
  }
  QWidget::keyPressEvent(event);
}

void ShortcutHelp::mousePressEvent(QMouseEvent* event) {
  if (!card_->geometry().contains(event->position().toPoint())) hide();
}

void ShortcutHelp::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.fillRect(rect(), ui::ThemeManager::instance().color(u"sh"));
}

}  // namespace nvr::client::screens::shortcuts
