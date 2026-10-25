#include "screens/alarm/alarm_widgets.h"

#include <cmath>

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSvgRenderer>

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

namespace {

// 캔버스 ● — 글리프 대신 채운 원(지름 ≈ 아이콘 칸의 0.6)
QPixmap dotPixmap(int px, const QColor& color, qreal dpr) {
  QPixmap pm(QSize(px, px) * dpr);
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  const qreal d = std::round(px * 0.62);
  p.drawEllipse(QRectF((px - d) / 2.0, (px - d) / 2.0, d, d));
  return pm;
}

}  // namespace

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
  if (icon_name_ == QLatin1String("dot")) {
    icon_->setPixmap(dotPixmap(icon_px_, tokenColor(token_), devicePixelRatioF()));
    return;
  }
  icon_->setPixmap(ui::iconPixmap(icon_name_, icon_px_, tokenColor(token_), devicePixelRatioF()));
}

// ---------------------------------------------------------------- 대응 절차 한 줄

SopRow::SopRow(const QString& label, QWidget* parent) : QAbstractButton(parent) {
  setText(label);
  setCheckable(true);
  setFont(ui::uiFontF(m::kTextHelp));
  setCursor(Qt::PointingHandCursor);
  setFocusPolicy(Qt::StrongFocus);
  setAttribute(Qt::WA_Hover);
  setAccessibleName(label);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

QSize SopRow::sizeHint() const {
  const QFontMetrics fm(font());
  // 캔버스: padding 6px 4px · 상자 15px 글리프 · 간격 8
  return {m::kSpaceXs * 2 + m::kIconXs + m::kSpaceMd + fm.horizontalAdvance(text()), m::kControl};
}

QSize SopRow::minimumSizeHint() const { return {m::kSpaceXs * 2 + m::kIconXs + m::kSpaceMd + 40, m::kControl}; }

void SopRow::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  auto& tm = ui::ThemeManager::instance();
  const bool on = isChecked();
  if (underMouse()) {
    p.setPen(Qt::NoPen);
    p.setBrush(tm.color(u"rs"));
    p.drawRoundedRect(QRectF(rect()), 5, 5);
  }
  // 상자(☐ · ☑) — 빈 상자 tx3, 체크 okt
  const QColor box = on ? tm.color(u"okt") : tm.color(u"tx3");
  const qreal s = m::kIconXs;
  const QRectF r(m::kSpaceXs + 0.5, (height() - s) / 2.0 + 0.5, s - 1, s - 1);
  p.setPen(QPen(box, 1.3));
  p.setBrush(Qt::NoBrush);
  p.drawRoundedRect(r, 2, 2);
  if (on) {
    QPainterPath check;
    check.moveTo(r.left() + r.width() * 0.22, r.top() + r.height() * 0.52);
    check.lineTo(r.left() + r.width() * 0.43, r.top() + r.height() * 0.72);
    check.lineTo(r.left() + r.width() * 0.80, r.top() + r.height() * 0.28);
    p.setPen(QPen(box, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(check);
  }
  // 글자 — 체크한 줄은 tx2, 아니면 tx
  p.setPen(on ? tm.color(u"tx2") : tm.color(u"tx"));
  p.setFont(font());
  const int x = m::kSpaceXs + m::kIconXs + m::kSpaceMd;
  p.drawText(QRect(x, 0, width() - x - m::kSpaceXs, height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine,
             fontMetrics().elidedText(text(), Qt::ElideRight, width() - x - m::kSpaceXs));
  if (hasFocus()) {
    p.setPen(QPen(tm.color(u"ac"), m::kFocusRing));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 5, 5);
  }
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

namespace {

// Alarm.dc.html 의 soundOn · soundOff 그대로(viewBox 24 · stroke 2 · 16px)
QByteArray speakerSvg(bool on, const QColor& c) {
  const QByteArray waves = on ? QByteArrayLiteral("<path d=\"M16 9a4 4 0 0 1 0 6M19 6a8 8 0 0 1 0 12\"/>")
                              : QByteArrayLiteral("<path d=\"M17 9l5 6M22 9l-5 6\"/>");
  return QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"") +
         c.name().toLatin1() + QByteArrayLiteral("\" stroke-width=\"2\"><path d=\"M4 9h4l5-4v14l-5-4H4z\"/>") + waves +
         QByteArrayLiteral("</svg>");
}

QPixmap speakerPixmap(bool on, int px, const QColor& c, qreal dpr) {
  QPixmap pm(QSize(px, px) * dpr);
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  QSvgRenderer svg(speakerSvg(on, c));
  svg.render(&p, QRectF(0, 0, px, px));
  return pm;
}

}  // namespace

QImage speakerImage(bool on, int px, const QColor& color) { return speakerPixmap(on, px, color, 1.0).toImage(); }

QIcon speakerIcon(bool on) {
  QIcon icon;
  auto& tm = ui::ThemeManager::instance();
  for (qreal dpr : {1.0, 1.5, 2.0}) {
    icon.addPixmap(speakerPixmap(on, m::kIcon, tm.color(u"tx2"), dpr), QIcon::Normal);
    icon.addPixmap(speakerPixmap(on, m::kIcon, tm.color(u"tx"), dpr), QIcon::Active);
    icon.addPixmap(speakerPixmap(on, m::kIcon, tm.color(u"txd"), dpr), QIcon::Disabled);
  }
  return icon;
}

}  // namespace nvr::client::screens::alarm
