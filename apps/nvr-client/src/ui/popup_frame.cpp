#include "ui/popup_frame.h"

#include <QPainter>

#include "ui/theme.h"

namespace nvr::client::ui {

PopupFrame::PopupFrame(QWidget* parent, int radius) : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint), radius_(radius) {
  setAttribute(Qt::WA_TranslucentBackground);  // 모서리 밖은 투명
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] { update(); });
}

void PopupFrame::paintEvent(QPaintEvent*) {
  const auto& tm = ThemeManager::instance();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(tm.color(u"ln3"), 1));
  p.setBrush(tm.color(u"pn"));
  p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius_, radius_);
}

}  // namespace nvr::client::ui
