#include "screens/discovery/discovery_widgets.h"

#include <algorithm>

#include <QAbstractItemView>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include "ui/icons.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::discovery {

namespace m = ui::metrics;

namespace {

constexpr int kDot = m::kIconMd + m::kSpace2xs;  // 22
constexpr int kBox = m::kSpaceLg + m::kSpace2xs;  // 14 — 체크 상자 · 라디오 · 스위치 손잡이

QColor tok(const QString& name) { return ui::ThemeManager::instance().color(name); }

QColor tokOr(const QVariant& v, const char* fallback) {
  const QString s = v.toString();
  return tok(s.isEmpty() ? QString::fromLatin1(fallback) : s);
}

// 체크 표시(두 선) — box 안에 pen 색으로
void drawCheck(QPainter* p, const QRectF& box, const QColor& color, qreal width) {
  QPainterPath path;
  path.moveTo(box.left() + box.width() * 0.22, box.top() + box.height() * 0.52);
  path.lineTo(box.left() + box.width() * 0.42, box.top() + box.height() * 0.72);
  path.lineTo(box.left() + box.width() * 0.78, box.top() + box.height() * 0.30);
  p->setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p->setBrush(Qt::NoBrush);
  p->drawPath(path);
}

}  // namespace

// ---- StepDot ----

StepDot::StepDot(int number, QWidget* parent) : QWidget(parent), number_(number) {
  setFixedSize(kDot, kDot);
  setProperty("stepState", state_);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

void StepDot::setState(const QString& state) {
  state_ = state;
  setProperty("stepState", state);
  setAccessibleName(QStringLiteral("%1단계 · %2")
                        .arg(number_)
                        .arg(state == QLatin1String("done") ? QStringLiteral("완료")
                             : state == QLatin1String("on") ? QStringLiteral("지금")
                                                            : QStringLiteral("남음")));
  update();
}

void StepDot::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  if (state_ == QLatin1String("on")) {
    p.setPen(Qt::NoPen);
    p.setBrush(tok(QStringLiteral("ac")));
  } else if (state_ == QLatin1String("done")) {
    p.setPen(QPen(tok(QStringLiteral("ok")), 1));
    p.setBrush(tok(QStringLiteral("okb")));
  } else {
    p.setPen(QPen(tok(QStringLiteral("ln3")), 1));
    p.setBrush(Qt::NoBrush);
  }
  p.drawEllipse(r);
  if (state_ == QLatin1String("done")) {
    const qreal inset = m::kSpaceSm;
    drawCheck(&p, r.adjusted(inset, inset, -inset, -inset), tok(QStringLiteral("okt")), m::kFocusRing);
    return;
  }
  p.setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  p.setPen(tok(state_ == QLatin1String("on") ? QStringLiteral("inv") : QStringLiteral("tx3")));
  p.drawText(rect(), Qt::AlignCenter, QString::number(number_));
}

// ---- Switch ----

Switch::Switch(QWidget* parent) : QAbstractButton(parent) {
  setCheckable(true);
  setCursor(Qt::ArrowCursor);
  setFocusPolicy(Qt::StrongFocus);
  setFixedSize(sizeHint());
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

QSize Switch::sizeHint() const { return {m::kControl + m::kSpaceSm, m::kBadge}; }

void Switch::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  if (!isEnabled()) p.setOpacity(ui::kDisabledOpacity);
  const bool on = isChecked();
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  p.setPen(QPen(tok(on ? QStringLiteral("ac") : QStringLiteral("ln3")), 1));
  p.setBrush(tok(on ? QStringLiteral("ac") : QStringLiteral("rs")));
  p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
  const qreal x = on ? width() - kBox - m::kSpace2xs - 1 : m::kSpace2xs + 1;
  p.setPen(Qt::NoPen);
  p.setBrush(tok(on ? QStringLiteral("inv") : QStringLiteral("tx3")));
  p.drawEllipse(QRectF(x, (height() - kBox) / 2.0, kBox, kBox));
  if (hasFocus()) {
    p.setPen(QPen(tok(QStringLiteral("ac")), m::kFocusRing));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
  }
}

// ---- CheckBox ----

CheckBox::CheckBox(const QString& text, QWidget* parent) : QCheckBox(text, parent) {
  setCursor(Qt::PointingHandCursor);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

QSize CheckBox::sizeHint() const {
  const int text_w = text().isEmpty() ? 0 : m::kSpaceSm + fontMetrics().horizontalAdvance(text());
  return {kBox + text_w + 2, std::max(kBox + 2, fontMetrics().height())};
}

void CheckBox::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  if (!isEnabled()) p.setOpacity(ui::kDisabledOpacity);
  const bool on = isChecked();
  const QRectF box(1.5, (height() - kBox) / 2.0 + 0.5, kBox - 1, kBox - 1);
  p.setPen(QPen(tok(on ? QStringLiteral("ac") : QStringLiteral("ln3")), 1));
  p.setBrush(tok(on ? QStringLiteral("ac") : QStringLiteral("bg")));
  p.drawRoundedRect(box, m::kRadiusXs, m::kRadiusXs);
  if (on) drawCheck(&p, box, tok(QStringLiteral("inv")), m::kFocusRing - 0.5);
  if (hasFocus()) {  // 포커스 링(ac 2px) — Switch 와 같다
    p.setPen(QPen(tok(QStringLiteral("ac")), m::kFocusRing));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(box.adjusted(-1, -1, 1, 1), m::kRadiusXs + 1, m::kRadiusXs + 1);
  }
  if (!text().isEmpty()) {
    p.setFont(font());
    p.setPen(tok(QStringLiteral("tx2")));
    p.drawText(QRectF(kBox + 2 + m::kSpaceSm, 0, width() - kBox - 2 - m::kSpaceSm, height()), Qt::AlignLeft | Qt::AlignVCenter,
               text());
  }
}

// ---- EmptySearchIcon ----

EmptySearchIcon::EmptySearchIcon(QWidget* parent) : QWidget(parent) {
  setFixedSize(m::kIconLg + m::kSpaceMd, m::kIconLg + m::kSpaceMd);  // 32
  setAccessibleName(QStringLiteral("응답 없음"));
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

void EmptySearchIcon::paintEvent(QPaintEvent*) {
  // 캔버스 svg(24 상자): circle(11, 11, r7) · path M20 20 l-4-4 · M8 11 h6, stroke 1.6
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const qreal s = width() / 24.0;
  p.scale(s, s);
  p.setPen(QPen(tok(QStringLiteral("tx4")), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.setBrush(Qt::NoBrush);
  p.drawEllipse(QPointF(11, 11), 7, 7);
  p.drawLine(QPointF(20, 20), QPointF(16, 16));
  p.drawLine(QPointF(8, 11), QPointF(14, 11));
}

// ---- ProgressStrip ----

ProgressStrip::ProgressStrip(QWidget* parent) : QWidget(parent) {
  setFixedSize(m::kControl * 3 + m::kSpaceSm, m::kSpaceSm);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

void ProgressStrip::setValue(double fraction) {
  value_ = std::clamp(fraction, 0.0, 1.0);
  setProperty("value", value_);
  update();
}

void ProgressStrip::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  const qreal radius = height() / 2.0;
  p.setBrush(tok(QStringLiteral("rs")));
  p.drawRoundedRect(rect(), radius, radius);
  if (value_ <= 0) return;
  p.setBrush(tok(QStringLiteral("ac")));
  p.drawRoundedRect(QRectF(0, 0, width() * value_, height()), radius, radius);
}

// ---- CellDelegate ----

CellDelegate::CellDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

QSize CellDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const {
  return QStyledItemDelegate::sizeHint(option, index);
}

void CellDelegate::paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const {
  p->save();
  p->setRenderHint(QPainter::Antialiasing);
  const QRect cell = option.rect;
  const auto* view = qobject_cast<const QAbstractItemView*>(option.widget);
  const QModelIndex first = index.sibling(index.row(), 0);
  const bool current = option.state & QStyle::State_Selected;
  const bool picked = first.data(kRowSelRole).toBool();
  const bool hover = (option.state & QStyle::State_MouseOver) && view && view->selectionMode() != QAbstractItemView::NoSelection;
  if (current || picked)
    p->fillRect(cell, tok(QStringLiteral("sel")));
  else if (hover)
    p->fillRect(cell, tok(QStringLiteral("rs")));
  if (current && index.column() == 0) p->fillRect(QRect(cell.left(), cell.top(), m::kFocusRing, cell.height()), tok(QStringLiteral("ac")));
  p->fillRect(QRect(cell.left(), cell.bottom(), cell.width(), 1), tok(QStringLiteral("ln")));

  // 칸이 꺼졌거나 표 전체가 잠기면(오류 뒤 직전 결과) 흐리게
  const bool enabled = (index.flags() & Qt::ItemIsEnabled) && (option.state & QStyle::State_Enabled);
  if (!enabled) p->setOpacity(ui::kDisabledOpacity);
  QRect r = cell.adjusted(m::kSpaceMd, 0, -m::kSpaceMd, 0);
  const QColor text_color = tokOr(index.data(kTokenRole), "tx");
  const qreal dpr = p->device() ? p->device()->devicePixelRatioF() : 1.0;

  // 체크 상자 · 라디오
  const QVariant check = index.data(Qt::CheckStateRole);
  if (check.isValid()) {
    const bool on = check.toInt() == Qt::Checked;
    const bool radio = index.data(kRadioRole).toBool();
    // 체크 상자만 있는 칸은 가운데, 라디오는 늘 왼쪽(옆에 "자동" 칩)
    const bool alone = !radio && index.data(Qt::DisplayRole).toString().isEmpty();
    const int x = alone ? cell.center().x() - kBox / 2 : r.left();
    const QRectF box(x + 0.5, cell.center().y() - kBox / 2 + 0.5, kBox - 1, kBox - 1);
    if (radio) {
      p->setPen(QPen(tok(on ? QStringLiteral("ac") : QStringLiteral("ln3")), 1));
      p->setBrush(tok(QStringLiteral("bg")));
      p->drawEllipse(box);
      if (on) {
        p->setPen(Qt::NoPen);
        p->setBrush(tok(QStringLiteral("ac")));
        const qreal in = m::kSpaceXs - 1;
        p->drawEllipse(box.adjusted(in, in, -in, -in));
      }
    } else {
      p->setPen(QPen(tok(on ? QStringLiteral("ac") : QStringLiteral("ln3")), 1));
      p->setBrush(on ? tok(QStringLiteral("ac")) : tok(QStringLiteral("bg")));
      p->drawRoundedRect(box, m::kRadiusXs, m::kRadiusXs);
      if (on) drawCheck(p, box, tok(QStringLiteral("inv")), m::kFocusRing - 0.5);
    }
    r.setLeft(x + kBox + m::kSpaceSm);
    if (index.data(kAutoRole).toBool()) {
      const QFont f = ui::uiFont(m::kTextXs);
      p->setFont(f);
      const QString t = QStringLiteral("자동");
      const int w = QFontMetrics(f).horizontalAdvance(t) + m::kSpaceSm;
      const QRect chip(r.left(), cell.center().y() - m::kIcon / 2, w, m::kIcon);
      p->setPen(QPen(tok(QStringLiteral("ln2")), 1));
      p->setBrush(Qt::NoBrush);
      p->drawRoundedRect(QRectF(chip).adjusted(0.5, 0.5, -0.5, -0.5), m::kRadiusXs, m::kRadiusXs);
      p->setPen(tok(QStringLiteral("tx3")));
      p->drawText(chip, Qt::AlignCenter, t);
      r.setLeft(chip.right() + m::kSpaceSm);
    }
  }

  // ONVIF 프로파일 칩
  const QStringList chips = index.data(kChipsRole).toStringList();
  if (!chips.isEmpty()) {
    const QFont f = ui::monoFont(m::kTextXs);
    p->setFont(f);
    int x = r.left();
    for (const QString& c : chips) {
      const int w = QFontMetrics(f).horizontalAdvance(c) + m::kSpaceMd + m::kSpace2xs;
      const QRect chip(x, cell.center().y() - m::kIcon / 2, w, m::kIcon);
      p->setPen(QPen(tok(QStringLiteral("ln3")), 1));
      p->setBrush(Qt::NoBrush);
      p->drawRoundedRect(QRectF(chip).adjusted(0.5, 0.5, -0.5, -0.5), m::kRadiusXs, m::kRadiusXs);
      p->setPen(tok(QStringLiteral("tx2")));
      p->drawText(chip, Qt::AlignCenter, c);
      x += w + m::kSpaceXs - 1;
    }
    p->restore();
    return;
  }

  const QString text = index.data(Qt::DisplayRole).toString();
  const QString sub = index.data(kSubRole).toString();
  const QString icon = index.data(kIconRole).toString();
  QFont font = index.data(kMonoRole).toBool() ? ui::monoFont(m::kTextSm) : ui::uiFont(m::kTextSm);
  if (const QVariant fv = index.data(Qt::FontRole); fv.isValid()) font = fv.value<QFont>();
  if (index.data(kBoldRole).toBool()) font.setWeight(QFont::DemiBold);
  const bool centered = index.data(Qt::TextAlignmentRole).toInt() & Qt::AlignHCenter;
  QString icon_token = index.data(kIconTokenRole).toString();
  if (icon_token.isEmpty()) icon_token = index.data(kTokenRole).toString();
  const QColor icon_color = tok(icon_token.isEmpty() ? QStringLiteral("tx") : icon_token);
  const int isz = centered ? m::kIcon : m::kIconXs;
  const QPixmap pm = icon.isEmpty() ? QPixmap() : ui::iconPixmap(icon, isz, icon_color, dpr);
  QFontMetrics fm(font);
  p->setFont(font);
  p->setPen(text_color);

  if (centered) {
    // 단계 칸: 가운데 아이콘(없으면 글자) + 아래 ms
    const int sub_h = sub.isEmpty() ? 0 : QFontMetrics(ui::monoFont(m::kTextXs)).height();
    const int top_h = pm.isNull() ? fm.height() : isz;
    int y = cell.center().y() - (top_h + sub_h) / 2;
    if (!pm.isNull())
      p->drawPixmap(cell.center().x() - isz / 2, y, pm);
    else
      p->drawText(QRect(cell.left(), y, cell.width(), top_h), Qt::AlignCenter, text);
    if (!sub.isEmpty()) {
      p->setFont(ui::monoFont(m::kTextXs));
      p->setPen(tok(QStringLiteral("tx3")));
      p->drawText(QRect(cell.left(), y + top_h, cell.width(), sub_h), Qt::AlignCenter, sub);
    }
    p->restore();
    return;
  }

  if (!sub.isEmpty()) {
    // 카메라 칸: 굵은 이름 + 고정폭 주소
    const QFont sf = ui::monoFont(m::kTextXs);
    const int h = fm.height() + QFontMetrics(sf).height();
    const int y = cell.center().y() - h / 2;
    p->drawText(QRect(r.left(), y, r.width(), fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                fm.elidedText(text, Qt::ElideRight, r.width()));
    p->setFont(sf);
    p->setPen(tok(QStringLiteral("tx3")));
    p->drawText(QRect(r.left(), y + fm.height(), r.width(), QFontMetrics(sf).height()), Qt::AlignLeft | Qt::AlignVCenter,
                QFontMetrics(sf).elidedText(sub, Qt::ElideRight, r.width()));
    p->restore();
    return;
  }

  if (!pm.isNull()) {
    p->drawPixmap(r.left(), cell.center().y() - isz / 2, pm);
    r.setLeft(r.left() + isz + m::kSpaceXs);
  }
  const Qt::Alignment align =
      index.data(Qt::TextAlignmentRole).isValid() ? Qt::Alignment(index.data(Qt::TextAlignmentRole).toInt()) : Qt::AlignLeft;
  p->drawText(r, (align & Qt::AlignHorizontal_Mask) | Qt::AlignVCenter, fm.elidedText(text, Qt::ElideRight, r.width()));
  p->restore();
}

bool CellDelegate::editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option,
                               const QModelIndex& index) {
  if (!(index.flags() & Qt::ItemIsUserCheckable) || !(index.flags() & Qt::ItemIsEnabled))
    return QStyledItemDelegate::editorEvent(event, model, option, index);
  if (event->type() == QEvent::MouseButtonRelease) {
    auto* me = static_cast<QMouseEvent*>(event);
    if (me->button() != Qt::LeftButton || !option.rect.contains(me->position().toPoint())) return false;
  } else if (event->type() == QEvent::KeyPress) {
    const int key = static_cast<QKeyEvent*>(event)->key();
    if (key != Qt::Key_Space && key != Qt::Key_Select) return false;
  } else {
    return event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick;
  }
  const bool on = index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
  return model->setData(index, on ? Qt::Unchecked : Qt::Checked, Qt::CheckStateRole);
}

}  // namespace nvr::client::screens::discovery
