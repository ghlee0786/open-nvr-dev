#include "screens/camera_settings/settings_widgets.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

#include "ui/help_button.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::camera_settings {

namespace m = ui::metrics;

QString settingsStyle() {
  return health::healthStyle() +
         QStringLiteral(
             " QLabel[chip=\"true\"] { border: 1px solid {{ln2}}; border-radius: %1px; padding: 1px 9px; color: {{tx2}}; }"
             " QLabel[chip=\"true\"][tone=\"ok\"] { color: {{okt}}; border-color: {{ok}}; background: {{okb}}; }"
             " QLabel[chip=\"true\"][tone=\"warn\"] { color: {{evt}}; border-color: {{wl}}; background: {{wb}}; }"
             " QLabel[chip=\"true\"][tone=\"bad\"] { color: {{rect}}; border-color: {{bl}}; background: {{bb}}; }"
             " QLabel[chip=\"true\"][tone=\"muted\"] { color: {{tx3}}; }"
             " QLabel[lb=\"true\"] { color: {{tx2}}; }"
             " QLabel[changed=\"true\"] { color: {{evt}}; }"
             " QFrame[strip=\"bad\"] { background: {{bb}}; border: none; border-bottom: 1px solid {{bl}}; }"
             " QFrame[strip=\"warn\"] { background: {{wb}}; border: none; border-bottom: 1px solid {{wl}}; }"
             " QFrame[strip] QLabel { background: transparent; }")
             .arg(m::kBadge / 2);
}

QLabel* chipLabel(const QString& object_name, QWidget* parent) {
  auto* l = new QLabel(parent);
  l->setObjectName(object_name);
  l->setProperty("chip", true);
  l->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
  l->setFixedHeight(m::kBadge);
  return l;
}

void setChip(QLabel* chip, const QString& text, Tone tone) {
  chip->setText(text);
  health::setTone(chip, tone);
}

QLabel* fieldLabel(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setProperty("lb", true);
  return l;
}

QLabel* changedLabel(const QString& object_name, QWidget* parent) {
  auto* l = new QLabel(QStringLiteral("● 변경됨"), parent);
  l->setObjectName(object_name);
  l->setProperty("changed", true);
  l->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
  l->hide();
  return l;
}

QHBoxLayout* cardHead(Card* card, const QString& title, QLabel* changed, const QString& help_title,
                      const QString& help_body, const QString& help_detail) {
  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceMd);
  auto* t = new QLabel(title, card);
  t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  row->addWidget(t);
  if (changed) row->addWidget(changed);
  row->addStretch(1);
  // ? 는 늘 줄 오른쪽 끝 — 더하는 버튼은 늘림과 ? 사이에 들어간다
  row->addWidget(new ui::HelpButton(help_title, help_body, help_detail, card));
  card->box()->addLayout(row);
  return row;
}

}  // namespace nvr::client::screens::camera_settings
