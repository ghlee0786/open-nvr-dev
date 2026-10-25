#include "screens/event_search/event_search_widgets.h"

#include <algorithm>

#include <QAbstractButton>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>
#include <QToolTip>

#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::event_search {

namespace m = ui::metrics;

namespace {

QColor tok(const char16_t* name) { return ui::ThemeManager::instance().color(QStringView(name)); }

QFont monoFont(int px) {
  QFont f;
  f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas")});
  f.setPixelSize(px);
  return f;
}

constexpr int kLabelH = 16;  // 아래 시각 글 줄
constexpr int kTipH = 22;    // 위 말풍선 자리

}  // namespace

// ---------------------------------------------------------------- HourBars

HourBars::HourBars(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("S6-07-bars"));
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);
  setMinimumHeight(kTipH + 90 + kLabelH);
  setAccessibleName(QStringLiteral("시각대별 분포"));
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { update(); });
}

void HourBars::setCounts(const QList<int>& counts) {
  counts_ = counts;
  update();
}

void HourBars::setRange(int from_s, int to_s) {
  from_s_ = from_s;
  to_s_ = to_s;
  update();
}

void HourBars::clearRange() { setRange(-1, -1); }

void HourBars::setSelected(int hour) {
  selected_ = hour;
  if (hour >= 0) focus_ = hour;
  update();
}

bool HourBars::inRange(int h) const {
  if (from_s_ < 0 || to_s_ < 0 || from_s_ == to_s_) return true;
  const int a = h * 3600, b = (h + 1) * 3600;  // 그 한 시간이 시각대와 겹치면 포함
  if (from_s_ < to_s_) return a < to_s_ && b > from_s_;
  return b > from_s_ || a < to_s_;
}

QRect HourBars::plotRect() const { return QRect(0, kTipH, width(), height() - kTipH - kLabelH); }

QRect HourBars::barRect(int h) const {
  const QRect pr = plotRect();
  const int gap = m::kSpace2xs;
  const double w = (pr.width() - gap * 23) / 24.0;
  const int x = pr.left() + static_cast<int>(h * (w + gap));
  const int max = counts_.isEmpty() ? 0 : *std::max_element(counts_.begin(), counts_.end());
  const int v = h < counts_.size() ? counts_[h] : 0;
  const int bh = max > 0 ? std::max(3, static_cast<int>(pr.height() * double(v) / max)) : 3;
  return QRect(x, pr.bottom() - bh + 1, std::max(1, static_cast<int>(w)), bh);
}

int HourBars::hourAt(const QPoint& p) const {
  const QRect pr = plotRect();
  if (p.y() < pr.top() || p.y() > pr.bottom() + kLabelH) return -1;
  for (int h = 0; h < 24; ++h) {
    const QRect r = barRect(h);
    if (p.x() >= r.left() - 1 && p.x() <= r.right() + 1) return h;
  }
  return -1;
}

void HourBars::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const QRect pr = plotRect();
  // 바닥선
  p.setPen(QPen(tok(u"ln3"), 1));
  p.drawLine(pr.left(), pr.bottom() + 1, pr.right(), pr.bottom() + 1);
  for (int h = 0; h < 24; ++h) {
    const QRect r = barRect(h);
    QPainterPath path;
    path.addRoundedRect(QRectF(r).adjusted(0, 0, 0, 3), 3, 3);  // 위 모서리만 둥글게(아래는 잘림)
    p.save();
    p.setClipRect(QRect(r.left(), r.top(), r.width(), r.height()));
    p.fillPath(path, inRange(h) ? tok(u"ac") : tok(u"ln3"));
    p.restore();
    if (h == selected_) {
      p.setPen(QPen(tok(u"tx"), 2));
      p.setBrush(Qt::NoBrush);
      p.drawRect(QRectF(r).adjusted(-2, -2, 2, 1));
    }
    if (hasFocus() && h == focus_ && h != selected_) {
      p.setPen(QPen(tok(u"ac"), 1, Qt::DotLine));
      p.drawRect(QRectF(r).adjusted(-2, -2, 2, 1));
    }
    if (h % 3 == 0) {
      p.setPen(tok(u"tx3"));
      p.setFont(monoFont(m::kTextXs));
      p.drawText(QRect(r.left(), pr.bottom() + 4, 30, kLabelH - 2), Qt::AlignLeft | Qt::AlignVCenter,
                 QStringLiteral("%1").arg(h, 2, 10, QLatin1Char('0')));
    }
  }
  // 고른 막대 위 말풍선
  if (selected_ >= 0 && selected_ < counts_.size()) {
    const QString tip = QStringLiteral("%1:00–%2:00 · %3건")
                            .arg(selected_, 2, 10, QLatin1Char('0'))
                            .arg((selected_ + 1) % 24 == 0 ? 24 : selected_ + 1, 2, 10, QLatin1Char('0'))
                            .arg(counts_[selected_]);
    p.setFont(ui::uiFont(m::kTextXs));
    const int tw = p.fontMetrics().horizontalAdvance(tip) + 2 * m::kSpaceMd;
    const QRect r = barRect(selected_);
    int x = std::clamp(r.center().x() - tw / 2, 0, std::max(0, width() - tw));
    const QRect box(x, 0, tw, kTipH - 2);
    p.setPen(QPen(tok(u"ln3"), 1));
    p.setBrush(tok(u"pn"));
    p.drawRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), m::kRadiusMd, m::kRadiusMd);
    p.setPen(tok(u"tx"));
    p.drawText(box, Qt::AlignCenter, tip);
  }
}

void HourBars::mouseReleaseEvent(QMouseEvent* e) {
  const int h = hourAt(e->position().toPoint());
  if (h >= 0 && e->button() == Qt::LeftButton) emit hourClicked(h);
}

void HourBars::mouseMoveEvent(QMouseEvent* e) {
  setCursor(hourAt(e->position().toPoint()) >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

void HourBars::keyPressEvent(QKeyEvent* e) {
  switch (e->key()) {
    case Qt::Key_Left: focus_ = (focus_ + 23) % 24; update(); return;
    case Qt::Key_Right: focus_ = (focus_ + 1) % 24; update(); return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Space: emit hourClicked(focus_); return;
    default: QWidget::keyPressEvent(e);
  }
}

bool HourBars::event(QEvent* e) {
  if (e->type() == QEvent::ToolTip) {
    auto* he = static_cast<QHelpEvent*>(e);
    const int h = hourAt(he->pos());
    if (h >= 0 && h < counts_.size())
      QToolTip::showText(he->globalPos(), QStringLiteral("%1시 %2건").arg(h, 2, 10, QLatin1Char('0')).arg(counts_[h]), this);
    else
      QToolTip::hideText();
    return true;
  }
  return QWidget::event(e);
}

// ---------------------------------------------------------------- EventCardDelegate

EventCardDelegate::EventCardDelegate(Source src, QObject* parent) : QStyledItemDelegate(parent), src_(std::move(src)) {}

int EventCardDelegate::cardHeight() { return 6 + kThumb + 6 + 18 + 18 + 6; }

QSize EventCardDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const {
  return {width_, cardHeight()};
}

void EventCardDelegate::paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const {
  p->save();
  p->setRenderHint(QPainter::Antialiasing);
  const bool sel = opt.state & QStyle::State_Selected;
  const QRectF card = QRectF(opt.rect).adjusted(kGap / 2.0, kGap / 2.0, -kGap / 2.0, -kGap / 2.0);
  p->setPen(QPen(sel ? tok(u"ac") : tok(u"ln"), sel ? 2 : 1));
  p->setBrush(sel ? tok(u"sel") : tok(u"pn"));
  p->drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), m::kRadiusMd, m::kRadiusMd);
  if ((opt.state & QStyle::State_HasFocus) && !sel) {
    p->setPen(QPen(tok(u"ac"), 1));
    p->setBrush(Qt::NoBrush);
    p->drawRoundedRect(card.adjusted(1.5, 1.5, -1.5, -1.5), m::kRadiusMd, m::kRadiusMd);
  }

  const int row = index.row();
  const QRect inner = card.toRect().adjusted(6, 6, -6, -6);
  const QRect thumb(inner.left(), inner.top(), inner.width(), kThumb);
  QPainterPath clip;
  clip.addRoundedRect(QRectF(thumb), m::kRadiusSm, m::kRadiusSm);
  p->save();
  p->setClipPath(clip);
  p->fillRect(thumb, ui::videoColor(u"vbg"));
  const QPixmap pm = src_.snapshot ? src_.snapshot(row) : QPixmap();
  if (!pm.isNull()) {
    const QSize s = pm.size().scaled(thumb.size(), Qt::KeepAspectRatioByExpanding);
    const QRect target(thumb.center().x() - s.width() / 2, thumb.center().y() - s.height() / 2, s.width(), s.height());
    p->drawPixmap(target, pm);
  } else if (src_.placeholder) {
    p->setPen(ui::videoColor(u"vtx3"));
    p->setFont(ui::uiFont(m::kTextXs));
    p->drawText(thumb.adjusted(0, 0, 0, -18), Qt::AlignCenter, src_.placeholder());
  }
  // 시각(영상 위 글 — vov 바탕 위 vtx)
  const QString t = src_.shortTime ? src_.shortTime(row) : QString();
  if (!t.isEmpty()) {
    p->setFont(monoFont(m::kTextXs));
    const int tw = p->fontMetrics().horizontalAdvance(t) + 8;
    const QRect tr(thumb.left() + 6, thumb.bottom() - 5 - 16, tw, 16);
    p->setPen(Qt::NoPen);
    p->setBrush(ui::videoColor(u"vov"));
    p->drawRoundedRect(tr, m::kRadiusXs, m::kRadiusXs);
    p->setPen(ui::videoColor(u"vtx"));
    p->drawText(tr, Qt::AlignCenter, t);
  }
  p->restore();

  const QAbstractItemModel* model = index.model();
  auto cell = [&](int col) { return model->index(row, col); };
  // 유형(심각도 기호 + 이름, 의미 색) · 확인 상태(오른쪽)
  const QRect line1(inner.left(), thumb.bottom() + 7, inner.width(), 18);
  const QString ack = cell(3).data().toString();
  p->setFont(ui::uiFont(m::kTextXs));
  const int aw = p->fontMetrics().horizontalAdvance(ack);
  p->setPen(cell(3).data(Qt::ForegroundRole).value<QColor>());
  p->drawText(line1, Qt::AlignRight | Qt::AlignVCenter, ack);
  QFont tf = ui::uiFont(m::kTextSm, QFont::DemiBold);
  p->setFont(tf);
  p->setPen(cell(1).data(Qt::ForegroundRole).value<QColor>());
  p->drawText(line1.adjusted(0, 0, -aw - 6, 0), Qt::AlignLeft | Qt::AlignVCenter,
              p->fontMetrics().elidedText(cell(1).data().toString(), Qt::ElideRight, line1.width() - aw - 6));
  // 카메라
  const QRect line2(inner.left(), line1.bottom() + 1, inner.width(), 18);
  p->setFont(ui::uiFont(m::kTextSm));
  p->setPen(tok(u"tx2"));
  p->drawText(line2, Qt::AlignLeft | Qt::AlignVCenter,
              p->fontMetrics().elidedText(cell(2).data().toString(), Qt::ElideRight, line2.width()));
  p->restore();
}

// ---------------------------------------------------------------- SnapshotView

SnapshotView::SnapshotView(QWidget* parent) : QWidget(parent) { setObjectName(QStringLiteral("S6-10-snapshot-view")); }

void SnapshotView::setPixmap(const QPixmap& pm) {
  pm_ = pm;
  update();
}

void SnapshotView::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  QPainterPath clip;
  clip.addRoundedRect(QRectF(rect()), m::kRadiusMd, m::kRadiusMd);
  p.setClipPath(clip);
  p.fillRect(rect(), ui::videoColor(u"vbg"));
  if (!pm_.isNull()) {
    const QSize s = pm_.size().scaled(size(), Qt::KeepAspectRatioByExpanding);
    p.drawPixmap(QRect(width() / 2 - s.width() / 2, height() / 2 - s.height() / 2, s.width(), s.height()), pm_);
  }
  const QString chip = QStringLiteral("스냅샷");
  p.setFont(ui::uiFont(m::kTextXs));
  const QRect r(8, 8, p.fontMetrics().horizontalAdvance(chip) + 12, 18);
  p.setPen(Qt::NoPen);
  p.setBrush(ui::videoColor(u"vov"));
  p.drawRoundedRect(r, m::kRadiusXs, m::kRadiusXs);
  p.setPen(ui::videoColor(u"vtx"));
  p.drawText(r, Qt::AlignCenter, chip);
}

// ---------------------------------------------------------------- 칩 · 세그먼트 · 아이콘

QToolButton* chipButton(const QString& id, const QString& text, QWidget* parent) {
  auto* b = new QToolButton(parent);
  b->setObjectName(id);
  b->setText(text);
  b->setCheckable(true);
  b->setProperty("chip", true);
  b->setFixedHeight(m::kControlSmall);
  return b;
}

QString chipStyleTemplate() {
  return QStringLiteral(
             " QToolButton[chip=\"true\"] { background: {{pn}}; color: {{tx}}; border: 1px solid {{ln2}}; padding: 0 %1px; "
             "font-size: %2px; }"
             " QToolButton[chip=\"true\"]:hover { background: {{rs}}; }"
             " QToolButton[chip=\"true\"]:checked { background: {{acb}}; border-color: {{ac}}; color: {{act}}; font-weight: 600; }"
             " QToolButton[chip=\"true\"]:disabled { color: {{txd}}; }"
             " QLabel[chipLabel=\"true\"] { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: 10px; padding: 1px %1px; "
             "font-size: %3px; }"
             " QLabel[muted=\"true\"] { color: {{tx3}}; }")
      .arg(m::kSpaceMd)
      .arg(m::kTextSm)
      .arg(m::kTextXs);
}

QIcon bookmarkIcon() {
  QIcon icon;
  for (qreal dpr : {1.0, 2.0}) {
    for (auto [mode, token] : {std::pair{QIcon::Normal, u"tx2"}, std::pair{QIcon::Active, u"tx"}}) {
      QPixmap pm(QSize(m::kIcon, m::kIcon) * dpr);
      pm.setDevicePixelRatio(dpr);
      pm.fill(Qt::transparent);
      QPainter p(&pm);
      p.setRenderHint(QPainter::Antialiasing);
      p.setPen(QPen(tok(token), 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      // Phosphor bookmark-simple(256 격자)을 16 으로: 56,224 / 56,40 … — 선 굵기 1/16
      QPainterPath path;
      path.moveTo(12.0, 14.0);
      path.lineTo(8.0, 11.5);
      path.lineTo(4.0, 14.0);
      path.lineTo(4.0, 3.0);
      path.quadTo(4.0, 2.5, 4.5, 2.5);
      path.lineTo(11.5, 2.5);
      path.quadTo(12.0, 2.5, 12.0, 3.0);
      path.closeSubpath();
      p.drawPath(path);
      p.end();
      icon.addPixmap(pm, mode);
    }
  }
  return icon;
}

QWidget* segmentWidget(const QString& name, QButtonGroup* group, const QList<std::pair<QAbstractButton*, int>>& buttons,
                       QWidget* parent) {
  auto* seg = new QWidget(parent);
  seg->setObjectName(name);
  seg->setAttribute(Qt::WA_StyledBackground);
  auto* box = new QHBoxLayout(seg);
  box->setContentsMargins(2, 2, 2, 2);
  box->setSpacing(2);
  for (const auto& [b, id] : buttons) {
    b->setParent(seg);
    group->addButton(b, id);
    box->addWidget(b);
  }
  ui::kit::setThemedStyle(
      seg, QStringLiteral("#%5 { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: %1px; }"
                          " #%5 QToolButton { background: transparent; color: {{tx3}}; border: 0; "
                          "border-radius: %2px; padding: 0 %3px; min-height: %4px; max-height: %4px; }"
                          " #%5 QToolButton:hover { background: {{rs}}; color: {{tx}}; }"
                          " #%5 QToolButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }")
               .arg(m::kRadiusMd)
               .arg(m::kRadiusSm)
               .arg(m::kSpaceLg)
               .arg(m::kControlSmall - 4)
               .arg(name));
  return seg;
}

}  // namespace nvr::client::screens::event_search
