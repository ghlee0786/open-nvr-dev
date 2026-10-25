#include "screens/roles/roles_widgets.h"

#include <algorithm>

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include <QWidget>

#include "ui/icons.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::roles {

namespace m = ui::metrics;

namespace {

QColor tok(QStringView name) { return ui::ThemeManager::instance().color(name); }

}  // namespace

// ---------------------------------------------------------------- FlowLayout

FlowLayout::FlowLayout(QWidget* parent, int hspace, int vspace) : QLayout(parent), hspace_(hspace), vspace_(vspace) {
  setContentsMargins(0, 0, 0, 0);
}

FlowLayout::~FlowLayout() {
  while (QLayoutItem* item = takeAt(0)) delete item;
}

void FlowLayout::addItem(QLayoutItem* item) { items_ << item; }

QLayoutItem* FlowLayout::itemAt(int index) const { return index >= 0 && index < items_.size() ? items_[index] : nullptr; }

QLayoutItem* FlowLayout::takeAt(int index) { return index >= 0 && index < items_.size() ? items_.takeAt(index) : nullptr; }

int FlowLayout::heightForWidth(int width) const { return place(QRect(0, 0, width, 0), false); }

QSize FlowLayout::minimumSize() const {
  QSize s;
  for (const QLayoutItem* item : items_) s = s.expandedTo(item->minimumSize());
  const QMargins mg = contentsMargins();
  return s + QSize(mg.left() + mg.right(), mg.top() + mg.bottom());
}

QSize FlowLayout::sizeHint() const {
  // 한 줄에 다 놓았을 때(넓이) — 실제 높이는 heightForWidth 가 정한다
  int w = 0, h = 0;
  for (const QLayoutItem* item : items_) {
    if (item->isEmpty()) continue;
    w += item->sizeHint().width() + (w > 0 ? hspace_ : 0);
    h = std::max(h, item->sizeHint().height());
  }
  const QMargins mg = contentsMargins();
  return {w + mg.left() + mg.right(), h + mg.top() + mg.bottom()};
}

void FlowLayout::setGeometry(const QRect& rect) {
  QLayout::setGeometry(rect);
  place(rect, true);
}

int FlowLayout::place(const QRect& rect, bool apply) const {
  const QRect area = rect.marginsRemoved(contentsMargins());
  int x = area.x(), y = area.y(), line = 0;
  for (QLayoutItem* item : items_) {
    if (item->isEmpty()) continue;
    const QSize hint = item->sizeHint();
    if (x > area.x() && x + hint.width() > area.right() + 1) {
      x = area.x();
      y += line + vspace_;
      line = 0;
    }
    if (apply) {
      // 한 줄 안에서는 세로 가운데
      item->setGeometry(QRect(QPoint(x, y), hint));
    }
    x += hint.width() + hspace_;
    line = std::max(line, hint.height());
  }
  if (apply) {
    // 줄마다 가운데 맞춤: 같은 줄의 높이로 다시 놓는다
    int ly = -1, lh = 0;
    QList<QLayoutItem*> row;
    auto flush = [&] {
      for (QLayoutItem* it : row) {
        QRect g = it->geometry();
        g.moveTop(ly + (lh - g.height()) / 2);
        it->setGeometry(g);
      }
      row.clear();
      lh = 0;
    };
    for (QLayoutItem* item : items_) {
      if (item->isEmpty()) continue;
      if (item->geometry().y() != ly) {
        flush();
        ly = item->geometry().y();
      }
      row << item;
      lh = std::max(lh, item->geometry().height());
    }
    flush();
  }
  const QMargins mg = contentsMargins();
  return y + line - rect.y() + mg.bottom();
}

// ---------------------------------------------------------------- PermCell

PermCell::PermCell(Size size, QWidget* parent) : QAbstractButton(parent), size_(size) {
  setCursor(Qt::PointingHandCursor);
  setFocusPolicy(size == Size::Cell ? Qt::StrongFocus : Qt::NoFocus);
  setProperty("cell", state_);
  setProperty("changed", false);
  const QSize s = sizeHint();
  setFixedSize(s);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

QSize PermCell::sizeHint() const { return size_ == Size::Cell ? QSize(32, m::kControlSmall) : QSize(18, 16); }

void PermCell::setCell(const QString& state, Mark shown, bool changed) {
  state_ = state;
  shown_ = shown;
  changed_ = changed;
  setProperty("cell", state);
  setProperty("changed", changed);
  setText(shown == Mark::Allow ? QStringLiteral("✓") : shown == Mark::Deny ? QStringLiteral("✕") : QStringLiteral("·"));
  update();
}

void PermCell::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  if (!isEnabled() && size_ == Size::Cell) p.setOpacity(0.55);
  const qreal radius = size_ == Size::Cell ? m::kRadiusSm : m::kRadiusXs;
  // 바깥 테두리(변경 · 포커스)가 들어갈 자리를 남긴다 — 칸 크기는 늘 같다
  const qreal inset = size_ == Size::Cell ? 3.0 : 0.5;
  const QRectF box = QRectF(rect()).adjusted(inset, inset, -inset, -inset);
  QColor fill = Qt::transparent, border, mark;
  Qt::PenStyle style = Qt::SolidLine;
  if (state_ == QLatin1String("allow")) fill = border = tok(u"ac"), mark = tok(u"inv");
  else if (state_ == QLatin1String("deny")) fill = border = tok(u"rec"), mark = tok(u"inv");
  else if (state_ == QLatin1String("inherit")) border = tok(u"ln3"), mark = tok(u"tx3"), style = Qt::DashLine;
  else border = tok(u"ln2"), mark = tok(u"tx4");
  QPen pen(border, 1, style);
  if (style == Qt::DashLine) pen.setDashPattern({3, 2});
  p.setPen(pen);
  p.setBrush(fill);
  p.drawRoundedRect(box, radius, radius);

  // 기호 — 선으로 그린다(글꼴 글리프가 아니다)
  const QPointF c = box.center();
  const qreal s = std::min(box.width(), box.height()) * 0.42;
  QPen mp(mark, size_ == Size::Cell ? 1.8 : 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(mp);
  p.setBrush(Qt::NoBrush);
  if (shown_ == Mark::Allow) {
    QPainterPath path;
    path.moveTo(c.x() - s * 0.5, c.y() + s * 0.02);
    path.lineTo(c.x() - s * 0.12, c.y() + s * 0.4);
    path.lineTo(c.x() + s * 0.55, c.y() - s * 0.38);
    p.drawPath(path);
  } else if (shown_ == Mark::Deny) {
    const qreal d = s * 0.42;
    p.drawLine(QPointF(c.x() - d, c.y() - d), QPointF(c.x() + d, c.y() + d));
    p.drawLine(QPointF(c.x() + d, c.y() - d), QPointF(c.x() - d, c.y() + d));
  } else {
    p.setPen(Qt::NoPen);
    p.setBrush(mark);
    p.drawEllipse(c, 1.3, 1.3);
  }

  if (size_ != Size::Cell) return;
  p.setOpacity(1.0);
  p.setBrush(Qt::NoBrush);
  if (changed_) {
    // 저장 전 변경 — evt 2px 점선(outline-offset 1)
    QPen cp(tok(u"evt"), 2, Qt::CustomDashLine);
    cp.setDashPattern({2, 1.5});
    p.setPen(cp);
    p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), radius + 1, radius + 1);
  }
  if (hasFocus()) {
    p.setPen(QPen(tok(u"ac"), m::kFocusRing));
    p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), radius + 1, radius + 1);
  }
}

// ---------------------------------------------------------------- StatusMark

StatusMark::StatusMark(const QString& object_name, QWidget* parent, bool chip) : QFrame(parent) {
  setObjectName(object_name);
  if (chip) {
    setProperty("chip", true);
    setFixedHeight(m::kBadge);
  }
  icon_px_ = chip ? m::kIconXs : m::kIconXs;
  auto* row = new QHBoxLayout(this);
  row->setContentsMargins(chip ? m::kBadgePadX + 2 : 0, 0, chip ? m::kBadgePadX + 2 : 0, 0);
  row->setSpacing(m::kSpaceXs);
  icon_ = new QLabel(this);
  icon_->setFixedSize(icon_px_, icon_px_);
  icon_->hide();
  row->addWidget(icon_, 0, Qt::AlignVCenter);
  text_ = new QLabel(this);
  text_->setFont(ui::uiFont(chip ? m::kTextSm : m::kTextSm, chip ? QFont::Medium : QFont::Normal));
  row->addWidget(text_, chip ? 0 : 1, Qt::AlignVCenter);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { repaintIcon(); });
}

void StatusMark::set(Sym sym, const QString& text, Tone tone) {
  sym_ = sym;
  tone_ = tone;
  text_->setText(text);
  health::setTone(text_, tone);
  health::setTone(this, tone);
  setToolTip(QString());
  repaintIcon();
}

QString StatusMark::text() const { return text_->text(); }

void StatusMark::setTextFont(const QFont& font) { text_->setFont(font); }

void StatusMark::repaintIcon() {
  static const char* const names[] = {"", "check-circle-fill", "x-circle-fill", "warning", "arrows-clockwise", "circle"};
  const QString name = QString::fromLatin1(names[static_cast<int>(sym_)]);
  if (name.isEmpty()) {
    icon_->hide();
    return;
  }
  const QColor color = tone_ == Tone::Ok     ? tok(u"okt")
                       : tone_ == Tone::Bad  ? tok(u"rect")
                       : tone_ == Tone::Warn ? tok(u"evt")
                       : tone_ == Tone::Muted ? tok(u"tx4")
                                              : tok(u"tx2");
  icon_->setPixmap(ui::iconPixmap(name, icon_px_, color, devicePixelRatioF()));
  icon_->show();
}

}  // namespace nvr::client::screens::roles
