#include "screens/health/health_widgets.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QToolButton>
#include <QVBoxLayout>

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

QString healthStyle() {
  return QStringLiteral(
             "QFrame[card=\"true\"] { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %1px; }"
             " QFrame[card=\"true\"][tone=\"warn\"] { border-color: {{wl}}; }"
             " QFrame[card=\"true\"][tone=\"bad\"] { border-color: {{rec}}; }"
             " QFrame[card=\"true\"] QLabel { background: transparent; border: none; }"
             " QLabel[muted=\"true\"] { color: {{tx3}}; }"
             " QLabel[tone=\"ok\"] { color: {{okt}}; }"
             " QLabel[tone=\"warn\"] { color: {{evt}}; }"
             " QLabel[tone=\"bad\"] { color: {{rect}}; }"
             " QLabel[tone=\"muted\"] { color: {{tx4}}; }"
             " QFrame[band=\"warn\"] { background: {{wb}}; border: 1px solid {{wl}}; border-radius: %1px; }"
             " QFrame[band=\"bad\"] { background: {{bb}}; border: 1px solid {{rec}}; border-radius: %1px; }")
      .arg(m::kRadiusLg);
}

Card::Card(QWidget* parent) : QFrame(parent) {
  setProperty("card", true);
  setAttribute(Qt::WA_StyledBackground);
  box_ = new QVBoxLayout(this);
  box_->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  box_->setSpacing(m::kSpaceMd);
}

StatCard::StatCard(const QString& key, const QString& object_name, QWidget* parent) : QFrame(parent) {
  setObjectName(object_name);
  setProperty("card", true);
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
  value_ = new QLabel(QStringLiteral("—"), this);
  value_->setObjectName(object_name + QStringLiteral("-value"));
  QFont big = ui::uiFont(m::kTextXl, QFont::DemiBold);
  ui::setTabularNumbers(big);
  value_->setFont(big);
  col->addWidget(value_);
  detail_ = mutedLabel(QString(), this);
  detail_->setObjectName(object_name + QStringLiteral("-detail"));
  detail_->setFont(ui::uiFont(m::kTextSm));
  // 카드 폭이 좁으면 설명이 잘리므로 줄을 바꾼다
  detail_->setWordWrap(true);
  col->addWidget(detail_);
}

void StatCard::set(const QString& value, const QString& detail, Tone tone) {
  value_->setText(value);
  detail_->setText(detail);
  tone_ = tone;
  setTone(value_, tone);
  // 테두리는 주의 · 심각만 — 정상 카드는 조용하게
  setTone(this, tone == Tone::Warn || tone == Tone::Bad ? tone : Tone::Normal);
}

QString StatCard::value() const { return value_->text(); }
QString StatCard::detail() const { return detail_->text(); }
void StatCard::addHeadWidget(QWidget* w) { head_->addWidget(w); }

}  // namespace nvr::client::screens::health
