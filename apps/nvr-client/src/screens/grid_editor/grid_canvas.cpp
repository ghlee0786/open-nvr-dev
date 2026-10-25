#include "screens/grid_editor/grid_canvas.h"

#include <algorithm>

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>

#include "common/json_util.h"
#include "layout/grid_engine.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::grid_editor {

namespace m = ui::metrics;

namespace {

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

QRect areaOf(const layout::Cell& c) { return QRect(c.c, c.r, c.cs, c.rs); }

bool merged(const layout::Cell& c) { return c.rs > 1 || c.cs > 1; }

QString spanText(const layout::Cell& c) {
  return merged(c) ? QStringLiteral("%1×%2").arg(c.rs).arg(c.cs) : QStringLiteral("R%1 C%2").arg(c.r + 1).arg(c.c + 1);
}

}  // namespace

// ---------------------------------------------------------------- GridCell

GridCell::GridCell(GridCanvas* canvas, const layout::Cell& cell) : QWidget(canvas), canvas_(canvas), cell_(cell) {
  setObjectName(QStringLiteral("S2-03-%1-%2").arg(cell.r).arg(cell.c));
  setProperty("selected", false);
  setProperty("camera", cell.camera ? qs(*cell.camera) : QString());
  setProperty("span", QStringLiteral("%1x%2").arg(cell.rs).arg(cell.cs));
  setFocusPolicy(Qt::StrongFocus);
  setCursor(Qt::PointingHandCursor);
  setCameraName({});
}

void GridCell::setSelected(bool on) {
  if (selected() == on) return;
  setProperty("selected", on);
  setCameraName(name_);  // 접근 이름에 "선택됨"
  update();
}

void GridCell::setCameraName(const QString& name) {
  name_ = name;
  QString text = QStringLiteral("%1행 %2열").arg(cell_.r + 1).arg(cell_.c + 1);
  text += merged(cell_) ? QStringLiteral(" %1 병합 칸").arg(spanText(cell_)) : QStringLiteral(" 칸");
  text += QStringLiteral(" · ") + (!cell_.camera ? QStringLiteral("빈 칸") : pending_ ? QStringLiteral("이름 불러오는 중") : name_);
  if (selected()) text += QStringLiteral(" · 선택됨");
  setAccessibleName(text);
  update();
}

void GridCell::setPending(bool pending) {
  if (pending_ == pending) return;
  pending_ = pending;
  setCameraName(name_);
}

void GridCell::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const bool sel = selected();
  const int border = sel ? 2 : 1;
  const QRectF box = QRectF(rect()).adjusted(border / 2.0, border / 2.0, -border / 2.0, -border / 2.0);
  p.setPen(QPen(token(sel ? "ac" : merged(cell_) ? "ln3" : "ln"), border));
  p.setBrush(token(sel ? "sel" : "pn"));
  p.drawRoundedRect(box, m::kRadiusSm + 1, m::kRadiusSm + 1);

  const QRect inner = rect().adjusted(m::kSpaceMd, m::kSpaceMd - 2, -m::kSpaceMd, -m::kSpaceMd + 2);
  // 칸 자리 "R1 C1" · "2×2" 는 요소 ID 같은 코드성 값 — 고정폭(캔버스 .mono 11px)
  p.setFont(ui::monoFont(m::kTextXs));
  p.setPen(token("tx4"));
  p.drawText(inner, Qt::AlignLeft | Qt::AlignTop, spanText(cell_));
  p.setFont(ui::uiFont(m::kTextBody));
  if (cell_.camera && pending_) {
    // 불러오는 중 — 이름 자리에 회색 자리 표시(공통 규칙: 불러오는 중 = 회색 자리 표시)
    const int h = 10, w = std::min(inner.width(), 96);
    p.setPen(Qt::NoPen);
    p.setBrush(token("ln2"));
    p.drawRoundedRect(QRectF(inner.left(), inner.bottom() - h - 2, w, h), m::kRadiusXs, m::kRadiusXs);
  } else {
    p.setPen(token(cell_.camera ? "tx" : "tx4"));
    const QString cam = cell_.camera ? name_ : QStringLiteral("빈 칸");
    p.drawText(inner, Qt::AlignLeft | Qt::AlignBottom, p.fontMetrics().elidedText(cam, Qt::ElideRight, inner.width()));
  }
  if (hasFocus()) {
    p.setPen(QPen(token("ac"), m::kFocusRing, Qt::DotLine));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(rect()).adjusted(3, 3, -3, -3), m::kRadiusSm, m::kRadiusSm);
  }
}

void GridCell::mousePressEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) canvas_->cellPressed(this, event->globalPosition().toPoint());
}

void GridCell::mouseMoveEvent(QMouseEvent* event) {
  if (event->buttons() & Qt::LeftButton) canvas_->cellMoved(event->globalPosition().toPoint());
}

void GridCell::mouseReleaseEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) canvas_->cellReleased(event->globalPosition().toPoint());
}

void GridCell::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Space && event->modifiers() == Qt::NoModifier) {
    canvas_->toggle(cell_.r, cell_.c);
    return;
  }
  QWidget::keyPressEvent(event);
}

// ---------------------------------------------------------------- GridCanvas

GridCanvas::GridCanvas(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("S2-03"));
  setMinimumSize(320, 240);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    update();
    for (GridCell* c : cells_) c->update();
  });
}

void GridCanvas::setGrid(const layout::Grid& grid) {
  grid_ = grid;
  qDeleteAll(cells_);
  cells_.clear();
  selected_.clear();
  pressing_ = dragged_ = false;
  for (const layout::Cell& c : grid_.cells) {
    auto* w = new GridCell(this, c);
    w->show();
    cells_.push_back(w);
  }
  refreshCells();
  place();
  emit selectionChanged();
}

void GridCanvas::setCameraNames(std::function<QString(const QString&)> names) {
  names_ = std::move(names);
  refreshCells();
}

void GridCanvas::setNamesPending(bool pending) {
  names_pending_ = pending;
  refreshCells();
}

void GridCanvas::refreshCells() {
  for (GridCell* w : cells_) {
    w->setPending(names_pending_);
    const QString id = w->cell().camera ? qs(*w->cell().camera) : QString();
    w->setCameraName(names_ && !id.isEmpty() ? names_(id) : id);
    bool on = false;
    for (const auto& [r, c] : selected_) on = on || areaOf(w->cell()).contains(QPoint(c, r));
    w->setSelected(on);
  }
}

void GridCanvas::place() {
  const QRect area = rect().adjusted(kGap, kGap, -kGap, -kGap);
  const std::vector<QRect> rects = layout::cellRects(grid_, area.size(), kGap);
  for (size_t i = 0; i < cells_.size() && i < rects.size(); ++i) cells_[i]->setGeometry(rects[i].translated(area.topLeft()));
}

void GridCanvas::resizeEvent(QResizeEvent*) { place(); }

void GridCanvas::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(token("ln"), 1));
  p.setBrush(token("rs"));
  p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), m::kRadiusLg, m::kRadiusLg);
}

std::vector<QPoint> GridCanvas::selection() const {
  std::vector<QPoint> out;
  for (const auto& [r, c] : selected_) out.emplace_back(c, r);
  return out;
}

QRect GridCanvas::selectionBounds() const {
  QRect out;
  for (const auto& [r, c] : selected_) out = out.united(QRect(c, r, 1, 1));
  return out;
}

void GridCanvas::clearSelection() {
  if (selected_.empty()) return;
  selected_.clear();
  refreshCells();
  emit selectionChanged();
}

void GridCanvas::toggle(int r, int c) {
  const int i = layout::cellAt(grid_, r, c);
  if (i < 0) return;
  const QRect a = areaOf(grid_.cells[static_cast<size_t>(i)]);
  bool on = false;
  for (int y = a.top(); y <= a.bottom(); ++y)
    for (int x = a.left(); x <= a.right(); ++x) on = on || selected_.count({y, x});
  for (int y = a.top(); y <= a.bottom(); ++y)
    for (int x = a.left(); x <= a.right(); ++x) {
      if (on)
        selected_.erase({y, x});
      else
        selected_.insert({y, x});
    }
  refreshCells();
  emit selectionChanged();
}

void GridCanvas::selectArea(const QRect& area) {
  const QRect a = area.intersected(QRect(0, 0, grid_.cols, grid_.rows));
  for (int y = a.top(); y <= a.bottom(); ++y)
    for (int x = a.left(); x <= a.right(); ++x) selected_.insert({y, x});
  refreshCells();
  emit selectionChanged();
}

GridCell* GridCanvas::cellWidget(int r, int c) const {
  const int i = layout::cellAt(grid_, r, c);
  return i >= 0 && static_cast<size_t>(i) < cells_.size() ? cells_[static_cast<size_t>(i)] : nullptr;
}

QPoint GridCanvas::spotAt(const QPoint& global) const {
  const QPoint p = mapFromGlobal(global) - QPoint(kGap, kGap);
  const int w = std::max(1, width() - 2 * kGap), h = std::max(1, height() - 2 * kGap);
  return QPoint(std::clamp(p.x() * grid_.cols / w, 0, grid_.cols - 1), std::clamp(p.y() * grid_.rows / h, 0, grid_.rows - 1));
}

void GridCanvas::cellPressed(GridCell* cell, const QPoint&) {
  pressing_ = true;
  dragged_ = false;
  anchor_ = current_ = QPoint(cell->cell().c, cell->cell().r);
  before_drag_ = selected_;
}

void GridCanvas::cellMoved(const QPoint& global) {
  if (!pressing_) return;
  const QPoint spot = spotAt(global);
  if (spot == current_ && !dragged_) return;
  current_ = spot;
  if (!dragged_ && current_ == anchor_) return;
  // 끌기: 누른 칸과 지금 칸을 감싸는 사각형을, 누르기 전 선택에 더한다
  dragged_ = true;
  selected_ = before_drag_;
  const QRect a(QPoint(std::min(anchor_.x(), current_.x()), std::min(anchor_.y(), current_.y())),
                QPoint(std::max(anchor_.x(), current_.x()), std::max(anchor_.y(), current_.y())));
  for (int y = a.top(); y <= a.bottom(); ++y)
    for (int x = a.left(); x <= a.right(); ++x) selected_.insert({y, x});
  refreshCells();
  emit selectionChanged();
}

void GridCanvas::cellReleased(const QPoint& global) {
  // 시험 드라이버의 끌기는 놓는 칸에 release 를 보낸다 — 그 자리까지 끈 것으로 본다
  if (!pressing_) return;
  cellMoved(global);
  pressing_ = false;
  if (!dragged_) toggle(anchor_.y(), anchor_.x());
  dragged_ = false;
}

}  // namespace nvr::client::screens::grid_editor
