#include "ui/kit/buttons.h"

#include <memory>

#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QTransform>

#include "ui/icons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/motion.h"
#include "ui/theme.h"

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
QPushButton* dangerButton(const QString& text, QWidget* parent) { return button("danger", text, parent); }

void setButtonSmall(QPushButton* button, bool on) {
  button->setProperty("buttonSize", on ? QStringLiteral("small") : QVariant());  // "size" 는 QWidget 의 속성이라 쓰지 않는다
  button->setFixedHeight(on ? metrics::kControlSmall : metrics::kControl);
  repolish(button);
}

void setButtonBusy(QPushButton* button, bool busy) {
  // 진행 표시용 상태는 버튼의 자식 타이머 하나(objectName "busySpinner")에 둔다 — 다시 불러도 쌓이지 않는다.
  auto* timer = button->findChild<QTimer*>(QStringLiteral("busySpinner"), Qt::FindDirectChildrenOnly);
  if (!busy) {
    if (!timer) return;
    delete timer;
    button->setIcon(button->property("nvrBusyIcon").value<QIcon>());
    button->setEnabled(button->property("nvrBusyEnabled").toBool());
    button->setProperty("nvrBusyIcon", QVariant());
    button->setProperty("busy", QVariant());
    return;
  }
  if (timer) return;
  button->setProperty("nvrBusyIcon", button->icon());
  button->setProperty("nvrBusyEnabled", button->isEnabled());
  button->setProperty("busy", true);
  button->setIconSize(QSize(metrics::kIcon, metrics::kIcon));
  button->setEnabled(false);
  timer = new QTimer(button);
  timer->setObjectName(QStringLiteral("busySpinner"));
  constexpr int kSteps = 12;
  auto frame = std::make_shared<int>(0);
  auto paint = [button, frame] {
    const QColor color = ThemeManager::instance().color(u"txd");
    const qreal dpr = button->devicePixelRatioF();
    QPixmap pm = iconPixmap(QStringLiteral("circle-notch"), metrics::kIcon, color, dpr);
    if (*frame != 0) {
      QTransform t;
      t.rotate(360.0 * *frame / kSteps);
      pm = pm.transformed(t, Qt::SmoothTransformation);
      // 돌리면 커진 가장자리를 잘라 크기를 그대로 둔다
      const QSize full(qRound(metrics::kIcon * dpr), qRound(metrics::kIcon * dpr));
      pm = pm.copy(QRect(QPoint((pm.width() - full.width()) / 2, (pm.height() - full.height()) / 2), full));
      pm.setDevicePixelRatio(dpr);
    }
    QIcon icon;
    icon.addPixmap(pm, QIcon::Normal);
    icon.addPixmap(pm, QIcon::Disabled);
    button->setIcon(icon);
  };
  paint();
  if (motion::reducedMotion()) return;  // 정지 표시
  timer->setInterval(motion::kSpinnerTurnMs / kSteps);
  QObject::connect(timer, &QTimer::timeout, button, [frame, paint] {
    *frame = (*frame + 1) % kSteps;
    paint();
  });
  timer->start();
}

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
