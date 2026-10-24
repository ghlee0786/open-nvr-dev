#include "ui/focus_ring.h"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QFocusEvent>
#include <QFocusFrame>
#include <QLineEdit>
#include <QPainter>
#include <QPointer>
#include <QStyleFactory>
#include <QTextEdit>

#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui {

namespace {

class FocusRing : public QFocusFrame {
 public:
  using QFocusFrame::QFocusFrame;

 protected:
  void paintEvent(QPaintEvent*) override {
    // 프레임은 위젯보다 사방으로 (링 + 간격) 만큼 크다(FocusRingStyle::pixelMetric). 바깥 2px 에만 선을 긋는다.
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(ThemeManager::instance().color(u"ac"), metrics::kFocusRing));
    p.setBrush(Qt::NoBrush);
    const qreal half = metrics::kFocusRing / 2.0;
    const int radius = metrics::kRadiusMd + metrics::kFocusGap;
    p.drawRoundedRect(QRectF(rect()).adjusted(half, half, -half, -half), radius, radius);
  }
};

bool ownsFocusDrawing(const QWidget* w) {
  return w->property("nvrOwnFocus").toBool() || qobject_cast<const QLineEdit*>(w) ||
         qobject_cast<const QAbstractSpinBox*>(w) || qobject_cast<const QTextEdit*>(w);
}

class FocusRingFilter : public QObject {
 public:
  using QObject::QObject;

  QWidget* target() const { return ring_ && ring_->isVisible() ? ring_->widget() : nullptr; }

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() != QEvent::FocusIn || !watched->isWidgetType()) return false;
    auto* w = static_cast<QWidget*>(watched);
    switch (static_cast<QFocusEvent*>(event)->reason()) {
      case Qt::TabFocusReason:
      case Qt::BacktabFocusReason:
      case Qt::ShortcutFocusReason:
        keyboard_ = true;
        break;
      case Qt::MouseFocusReason:
        keyboard_ = false;
        break;
      default:  // 팝업 닫힘 · 창 활성화 등은 직전 방식(키보드/마우스)을 따른다
        break;
    }
    if (!keyboard_ || w->isWindow() || ownsFocusDrawing(w)) {
      if (ring_) ring_->setWidget(nullptr);
      return false;
    }
    // 링은 위젯의 부모 밑에 붙으므로 창이 닫히면 함께 지워진다 — 그때는 새로 만든다.
    if (!ring_) ring_ = new FocusRing(w);
    ring_->setWidget(w);
    ring_->show();
    return false;
  }

 private:
  QPointer<FocusRing> ring_;
  bool keyboard_ = false;
};

FocusRingFilter* filter() {
  static FocusRingFilter* f = [] {
    auto* created = new FocusRingFilter(qApp);
    qApp->installEventFilter(created);
    return created;
  }();
  return f;
}

}  // namespace

FocusRingStyle::FocusRingStyle() : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}

void FocusRingStyle::drawPrimitive(PrimitiveElement pe, const QStyleOption* option, QPainter* painter,
                                   const QWidget* widget) const {
  if (pe == PE_FrameFocusRect) return;  // 링은 FocusRing 이 그린다
  QProxyStyle::drawPrimitive(pe, option, painter, widget);
}

int FocusRingStyle::pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* widget) const {
  if (metric == PM_FocusFrameHMargin || metric == PM_FocusFrameVMargin) return metrics::kFocusRing + metrics::kFocusGap;
  return QProxyStyle::pixelMetric(metric, option, widget);
}

void installFocusRing() { filter(); }

QWidget* focusRingTarget() { return filter()->target(); }

}  // namespace nvr::client::ui
