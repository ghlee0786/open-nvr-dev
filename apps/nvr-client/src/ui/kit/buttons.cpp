#include "ui/kit/buttons.h"

#include <QPushButton>
#include <QToolButton>

#include "ui/icons.h"
#include "ui/metrics.h"

namespace nvr::client::ui::kit {

namespace {

QPushButton* button(const char* kind, const QString& text, QWidget* parent) {
  auto* b = new QPushButton(text, parent);
  if (kind) b->setProperty("kind", QString::fromLatin1(kind));
  b->setFixedHeight(metrics::kControl);  // 상태가 바뀌어도 크기가 변하지 않게
  return b;
}

}  // namespace

QPushButton* primaryButton(const QString& text, QWidget* parent) { return button("primary", text, parent); }
QPushButton* secondaryButton(const QString& text, QWidget* parent) { return button(nullptr, text, parent); }
QPushButton* ghostButton(const QString& text, QWidget* parent) { return button("ghost", text, parent); }

QString tooltipWithKey(const QString& name, const QKeySequence& key) {
  if (key.isEmpty()) return name;
  return QStringLiteral("%1 (%2)").arg(name, key.toString(QKeySequence::NativeText));
}

QToolButton* iconButton(const QString& icon, const QString& name, QWidget* parent, IconSize size,
                        const QKeySequence& key) {
  auto* b = new QToolButton(parent);
  const int px = size == IconSize::Small ? metrics::kControlSmall : metrics::kControl;
  b->setIcon(themedIcon(icon));
  b->setIconSize(QSize(metrics::kIcon, metrics::kIcon));
  b->setFixedSize(px, px);
  b->setAccessibleName(name);
  b->setToolTip(tooltipWithKey(name, key));
  b->setAutoRaise(true);
  return b;
}

}  // namespace nvr::client::ui::kit
