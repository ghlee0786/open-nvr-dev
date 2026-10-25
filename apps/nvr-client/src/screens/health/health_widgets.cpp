#include "screens/health/health_widgets.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QToolButton>
#include <QVBoxLayout>

#include "ui/icons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::health {

namespace m = ui::metrics;

QString toneId(Tone t) {
  switch (t) {
    case Tone::Ok: return QStringLiteral("ok");
    case Tone::Warn: return QStringLiteral("warn");
    case Tone::Bad: return QStringLiteral("bad");
    case Tone::Muted: return QStringLiteral("muted");
    case Tone::Normal: break;
  }
  return QStringLiteral("normal");
}

void setTone(QWidget* w, Tone t) {
  if (w->property("tone").toString() == toneId(t)) return;
  w->setProperty("tone", toneId(t));
  ui::kit::repolish(w);
}

QLabel* mutedLabel(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setProperty("muted", true);
  return l;
}

QToolButton* segButton(const QString& text, const QString& object_name, QWidget* parent) {
  auto* b = new QToolButton(parent);
  b->setObjectName(object_name);
  b->setText(text);
  b->setCheckable(true);
  b->setAutoRaise(true);
  b->setFixedHeight(m::kControlSmall);
  return b;
}

QFrame* segGroup(const QList<QToolButton*>& buttons, const QString& object_name, QWidget* parent) {
  auto* f = new QFrame(parent);
  f->setObjectName(object_name);
  f->setProperty("seg", true);
  f->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(f);
  row->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  row->setSpacing(m::kSpace2xs);
  for (QToolButton* b : buttons) {
    b->setParent(f);
    b->setProperty("seg", true);
    row->addWidget(b);
  }
  return f;
}

QString healthStyle() {
  return QStringLiteral(
             "QFrame[card=\"true\"] { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %1px; }"
             " QFrame[card=\"true\"][tone=\"warn\"] { border-color: {{wl}}; }"
             " QFrame[card=\"true\"][tone=\"bad\"] { border-color: {{rec}}; }"
             " QFrame[stat=\"true\"][tone=\"bad\"] { border: 2px solid {{bl}}; }"
             " QFrame[card=\"true\"] QLabel { background: transparent; border: none; }"
             " QLabel[muted=\"true\"] { color: {{tx3}}; }"
             " QLabel[tone=\"ok\"] { color: {{okt}}; }"
             " QLabel[tone=\"warn\"] { color: {{evt}}; }"
             " QLabel[tone=\"bad\"] { color: {{rect}}; }"
             " QLabel[tone=\"muted\"] { color: {{tx4}}; }"
             " QFrame[band=\"warn\"] { background: {{wb}}; border: 1px solid {{wl}}; border-radius: %1px; }"
             " QFrame[band=\"bad\"] { background: {{bb}}; border: 1px solid {{rec}}; border-radius: %1px; }"
             " QFrame[band=\"crypto\"] { background: {{bb}}; border: 2px solid {{rec}}; border-radius: %1px; }"
             " QFrame[band=\"strip\"] { background: {{wb}}; border: none; border-bottom: 1px solid {{wl}}; }"
             " QFrame[confirm=\"true\"] { background: {{rs}}; border: 1px solid {{ln3}}; border-radius: %2px; }"
             " QFrame[confirm=\"true\"] QLabel { background: transparent; border: none; }"
             " QFrame[seg=\"true\"] { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: %2px; }"
             " QFrame[seg=\"true\"] QToolButton { background: transparent; border: none; border-radius: %3px; color: {{tx3}};"
             " padding: 0 %4px; }"
             " QFrame[seg=\"true\"] QToolButton:hover:!checked { color: {{tx}}; }"
             " QFrame[seg=\"true\"] QToolButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }"
             " QFrame QLabel[chip=\"true\"] { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: %5px; padding: 1px %4px; }")
      .arg(m::kRadiusLg)
      .arg(m::kRadiusMd)
      .arg(m::kRadiusSm)
      .arg(m::kSpaceLg)
      .arg(m::kRadiusXl);
}

QString markIcon(Mark mk) {
  switch (mk) {
    case Mark::Ok: return QStringLiteral("check-circle-fill");
    case Mark::Warn: return QStringLiteral("triangle-fill");
    case Mark::Bad: return QStringLiteral("x-circle-fill");
    case Mark::Gap: return QStringLiteral("warning");
    case Mark::Critical: return QStringLiteral("diamond-fill");
    case Mark::Info: return QStringLiteral("info");
    case Mark::Idle: return QStringLiteral("circle");
    case Mark::None: break;
  }
  return {};
}

QString markToken(Mark mk) {
  switch (mk) {
    case Mark::Ok: return QStringLiteral("okt");
    case Mark::Warn: return QStringLiteral("evt");
    case Mark::Bad:
    case Mark::Gap:
    case Mark::Critical: return QStringLiteral("rect");
    case Mark::Info: return QStringLiteral("tx2");
    case Mark::Idle: return QStringLiteral("tx3");
    case Mark::None: break;
  }
  return {};
}

Mark markFor(Tone t) {
  switch (t) {
    case Tone::Ok: return Mark::Ok;
    case Tone::Warn: return Mark::Warn;
    case Tone::Bad: return Mark::Bad;
    default: return Mark::None;
  }
}

namespace {

Tone toneFor(Mark mk) {
  switch (mk) {
    case Mark::Ok: return Tone::Ok;
    case Mark::Warn: return Tone::Warn;
    case Mark::Bad:
    case Mark::Gap:
    case Mark::Critical: return Tone::Bad;
    case Mark::Idle: return Tone::Muted;
    default: return Tone::Normal;
  }
}

void paintMark(QLabel* icon, Mark mk, int px) {
  const QString name = markIcon(mk);
  icon->setVisible(!name.isEmpty());
  if (name.isEmpty()) return;
  icon->setPixmap(ui::iconPixmap(name, px, ui::ThemeManager::instance().color(markToken(mk)), icon->devicePixelRatioF()));
}

}  // namespace

// ---------------------------------------------------------------- StatusText

StatusText::StatusText(QWidget* parent) : QWidget(parent), px_(m::kIconXs) {
  auto* row = new QHBoxLayout(this);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceSm);
  icon_ = new QLabel(this);
  icon_->setFixedSize(px_, px_);
  icon_->hide();
  text_ = new QLabel(this);
  row->addWidget(icon_, 0, Qt::AlignVCenter);
  row->addWidget(text_);
  // 글자 폭만큼만 — 줄 안에서 옆 요소를 밀어내지 않는다
  setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { repaintIcon(); });
}

void StatusText::set(Mark mark, const QString& text, Tone tone) {
  mark_ = mark;
  text_->setText(text);
  setProperty("mark", markIcon(mark));
  setTone(text_, tone == Tone::Normal ? toneFor(mark) : tone);
  repaintIcon();
}

QString StatusText::text() const { return text_->text(); }

void StatusText::setIconSize(int px) {
  px_ = px;
  icon_->setFixedSize(px, px);
  repaintIcon();
}

void StatusText::repaintIcon() { paintMark(icon_, mark_, px_); }

bool StatusText::event(QEvent* e) {
  if (e->type() == QEvent::DevicePixelRatioChange) repaintIcon();
  return QWidget::event(e);
}

// ---------------------------------------------------------------- Card

Card::Card(QWidget* parent) : QFrame(parent) {
  setProperty("card", true);
  setAttribute(Qt::WA_StyledBackground);
  box_ = new QVBoxLayout(this);
  box_->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  box_->setSpacing(m::kSpaceMd);
}

// ---------------------------------------------------------------- StatCard

StatCard::StatCard(const QString& key, const QString& object_name, QWidget* parent) : QFrame(parent) {
  setObjectName(object_name);
  setProperty("card", true);
  setProperty("stat", true);
  setAttribute(Qt::WA_StyledBackground);
  setMinimumWidth(150);
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  col->setSpacing(m::kSpace2xs);
  head_ = new QHBoxLayout;
  head_->setSpacing(m::kSpaceSm);
  key_ = mutedLabel(key, this);
  key_->setFont(ui::uiFont(m::kTextSm));
  head_->addWidget(key_, 1);
  col->addLayout(head_);
  value_row_ = new QHBoxLayout;
  value_row_->setSpacing(m::kSpaceSm);
  mark_icon_ = new QLabel(this);
  mark_icon_->setObjectName(object_name + QStringLiteral("-mark"));
  mark_icon_->setFixedSize(m::kIcon, m::kIcon);
  mark_icon_->hide();
  value_ = new QLabel(QStringLiteral("—"), this);
  value_->setObjectName(object_name + QStringLiteral("-value"));
  QFont big = ui::uiFont(m::kTextXl, QFont::DemiBold);
  ui::setTabularNumbers(big);
  value_->setFont(big);
  value_row_->addWidget(mark_icon_, 0, Qt::AlignVCenter);
  value_row_->addWidget(value_, 0, Qt::AlignVCenter);
  value_row_->addStretch();
  col->addLayout(value_row_);
  detail_ = mutedLabel(QString(), this);
  detail_->setObjectName(object_name + QStringLiteral("-detail"));
  detail_->setFont(ui::uiFont(m::kTextXs));
  // 카드 폭이 좁으면 설명이 잘리므로 줄을 바꾼다
  detail_->setWordWrap(true);
  col->addWidget(detail_);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { repaintMark(); });
}

void StatCard::set(const QString& value, const QString& detail, Tone tone) { set(markFor(tone), value, detail, tone); }

void StatCard::set(Mark mark, const QString& value, const QString& detail, Tone tone) {
  value_->setText(value);
  detail_->setText(detail);
  tone_ = tone;
  mark_ = mark;
  setProperty("mark", markIcon(mark));
  setTone(value_, tone);
  // 테두리는 주의 · 심각만 — 정상 카드는 조용하게
  setTone(this, tone == Tone::Warn || tone == Tone::Bad ? tone : Tone::Normal);
  repaintMark();
}

void StatCard::repaintMark() { paintMark(mark_icon_, mark_, m::kIcon); }

bool StatCard::event(QEvent* e) {
  if (e->type() == QEvent::DevicePixelRatioChange) repaintMark();
  return QFrame::event(e);
}

QString StatCard::value() const { return value_->text(); }
QString StatCard::detail() const { return detail_->text(); }
void StatCard::addHeadWidget(QWidget* w) { head_->addWidget(w); }
void StatCard::addValueSuffix(QWidget* w) { value_row_->insertWidget(value_row_->count() - 1, w, 0, Qt::AlignBottom); }
void StatCard::setValueFont(const QFont& f) { value_->setFont(f); }

}  // namespace nvr::client::screens::health
