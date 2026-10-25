#include "screens/alarm/alarm_widgets.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

#include "ui/icons.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::alarm {

namespace m = ui::metrics;

QColor tokenColor(const QString& token) {
  if (token.startsWith(QLatin1Char('v'))) {
    const QColor v = ui::videoColor(token);
    if (v.isValid()) return v;
  }
  return ui::ThemeManager::instance().color(token);
}

SymLabel::SymLabel(const QString& icon, const QString& token, const QString& text, int text_px, QWidget* parent,
                   int icon_px)
    : QWidget(parent), icon_name_(icon), token_(token), icon_px_(icon_px > 0 ? icon_px : m::kIconXs) {
  auto* row = new QHBoxLayout(this);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceXs);
  icon_ = new QLabel(this);
  icon_->setObjectName(QStringLiteral("symIcon"));
  icon_->setFixedSize(icon_px_, icon_px_);
  icon_->setAccessibleName(QString());
  text_ = new QLabel(text, this);
  text_->setObjectName(QStringLiteral("symText"));
  text_->setFont(ui::uiFont(text_px, QFont::DemiBold));
  row->addWidget(icon_, 0, Qt::AlignVCenter);
  row->addWidget(text_, 0, Qt::AlignVCenter);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { repaintIcon(); });
  repaintIcon();
}

void SymLabel::setSymbol(const QString& icon, const QString& token) {
  if (icon == icon_name_ && token == token_) return;
  icon_name_ = icon;
  token_ = token;
  repaintIcon();
}

void SymLabel::setText(const QString& text) { text_->setText(text); }
QString SymLabel::text() const { return text_->text(); }

bool SymLabel::event(QEvent* e) {
  if (e->type() == QEvent::DevicePixelRatioChange || e->type() == QEvent::ScreenChangeInternal) repaintIcon();
  return QWidget::event(e);
}

void SymLabel::repaintIcon() {
  icon_->setVisible(!icon_name_.isEmpty());
  if (icon_name_.isEmpty()) return;
  icon_->setPixmap(ui::iconPixmap(icon_name_, icon_px_, tokenColor(token_), devicePixelRatioF()));
}

// ---------------------------------------------------------------- 알람 모니터 그림

MonitorDiagram::MonitorDiagram(QWidget* parent) : QWidget(parent) {
  setFixedSize(sizeHint());
  setAccessibleName(QStringLiteral("알람 모니터 배치 그림"));
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

QSize MonitorDiagram::sizeHint() const { return {96, 48}; }

void MonitorDiagram::setAlarmMonitor(bool on) {
  if (on_ == on) return;
  on_ = on;
  update();
}

void MonitorDiagram::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  auto& tm = ui::ThemeManager::instance();
  // 주 창(왼쪽)
  p.setPen(QPen(tm.color(u"ln3"), 1));
  p.setBrush(tm.color(u"rs"));
  p.drawRoundedRect(QRectF(1.5, 6.5, 44, 30), 2, 2);
  // 알람 모니터(오른쪽) — 지정되어 있으면 위험 면
  p.setPen(QPen(on_ ? tm.color(u"rec") : tm.color(u"ln3"), 1));
  p.setBrush(on_ ? tm.color(u"bb") : tm.color(u"rs"));
  p.drawRoundedRect(QRectF(51.5, 6.5, 44, 30), 2, 2);
  // 없으면 주 창 위 팝업
  if (!on_) {
    p.setPen(QPen(tm.color(u"rec"), 1));
    p.setBrush(tm.color(u"bb"));
    p.drawRoundedRect(QRectF(9.5, 12.5, 28, 18), 1.5, 1.5);
  }
  // 받침
  p.setPen(QPen(tm.color(u"ln3"), 1));
  p.drawLine(QPointF(18.5, 36.5), QPointF(18.5, 42.5));
  p.drawLine(QPointF(12.5, 42.5), QPointF(24.5, 42.5));
  p.drawLine(QPointF(68.5, 36.5), QPointF(68.5, 42.5));
  p.drawLine(QPointF(62.5, 42.5), QPointF(74.5, 42.5));
}

// ---------------------------------------------------------------- 소리 아이콘

QIcon speakerIcon(bool on) {
  QIcon icon;
  auto draw = [on](const QColor& c, qreal dpr) {
    const int px = m::kIcon;
    QPixmap pm(QSize(px, px) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(px / 24.0, px / 24.0);  // 24 격자에 그리고 16 으로 줄인다(선 1.5 → 1px)
    p.setPen(QPen(c, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPainterPath body;
    body.moveTo(4, 9);
    body.lineTo(8, 9);
    body.lineTo(13, 5);
    body.lineTo(13, 19);
    body.lineTo(8, 15);
    body.lineTo(4, 15);
    body.closeSubpath();
    p.drawPath(body);
    if (on) {
      p.drawArc(QRectF(12, 8, 8, 8), -60 * 16, 120 * 16);
      p.drawArc(QRectF(11, 5, 14, 14), -60 * 16, 120 * 16);
    } else {
      p.drawLine(QPointF(17, 9), QPointF(22, 15));
      p.drawLine(QPointF(22, 9), QPointF(17, 15));
    }
    return pm;
  };
  for (qreal dpr : {1.0, 1.5, 2.0}) {
    icon.addPixmap(draw(ui::ThemeManager::instance().color(u"tx2"), dpr), QIcon::Normal);
    icon.addPixmap(draw(ui::ThemeManager::instance().color(u"tx"), dpr), QIcon::Active);
    QColor d = ui::ThemeManager::instance().color(u"txd");
    icon.addPixmap(draw(d, dpr), QIcon::Disabled);
  }
  return icon;
}

}  // namespace nvr::client::screens::alarm
