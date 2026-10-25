#include "screens/camera_settings/mask_canvas.h"

#include <algorithm>

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::camera_settings {

namespace m = ui::metrics;

namespace {

constexpr double kCloseRadius = 8;  // 첫 점 근처를 누르면 닫는다(px)
constexpr double kMinDrag = 4;      // 이보다 적게 끌면 누른 것으로 본다(px)

}  // namespace

MaskCanvas::MaskCanvas(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("S22-01-canvas"));
  setAccessibleName(QStringLiteral("마스크 편집 영역"));
  setAttribute(Qt::WA_TranslucentBackground);
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { update(); });
}

void MaskCanvas::setMasks(std::vector<Mask> masks) {
  masks_ = std::move(masks);
  pending_.clear();
  dragging_ = false;
  if (std::none_of(masks_.begin(), masks_.end(), [&](const Mask& mk) { return mk.id == selected_; }))
    select(masks_.empty() ? QString() : masks_.front().id);
  update();
}

void MaskCanvas::setTool(Tool tool) {
  tool_ = tool;
  pending_.clear();
  dragging_ = false;
  setCursor(tool == Tool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
  update();
}

void MaskCanvas::setReadOnly(bool ro) {
  read_only_ = ro;
  if (ro) setTool(Tool::Select);
}

void MaskCanvas::select(const QString& id) {
  if (selected_ == id) return;
  selected_ = id;
  update();
  emit selectionChanged(id);
}

bool MaskCanvas::removeSelected() {
  if (read_only_) return false;
  auto it = std::find_if(masks_.begin(), masks_.end(), [&](const Mask& mk) { return mk.id == selected_; });
  if (it == masks_.end()) return false;
  it = masks_.erase(it);
  select(masks_.empty() ? QString() : (it != masks_.end() ? it->id : masks_.back().id));
  update();
  emit masksChanged();
  return true;
}

QPointF MaskCanvas::norm(QPointF p) const {
  return {std::clamp(p.x() / std::max(1, width()), 0.0, 1.0), std::clamp(p.y() / std::max(1, height()), 0.0, 1.0)};
}

QPointF MaskCanvas::px(QPointF n) const { return {n.x() * width(), n.y() * height()}; }

QPolygonF MaskCanvas::polygonPx(const Mask& mk) const {
  QPolygonF poly;
  for (const QPointF& p : mk.points) poly << px(p);
  return poly;
}

void MaskCanvas::add(Mask mk) {
  QString id;
  do id = QStringLiteral("m%1").arg(next_id_++);
  while (std::any_of(masks_.begin(), masks_.end(), [&](const Mask& x) { return x.id == id; }));
  mk.id = id;
  mk.name = QStringLiteral("마스크 %1").arg(nextMaskNumber(masks_));
  masks_.push_back(std::move(mk));
  select(masks_.back().id);
  update();
  emit masksChanged();
}

void MaskCanvas::closePolygon() {
  if (pending_.size() >= 3) {
    Mask mk;
    mk.kind = Mask::Kind::Polygon;
    mk.points = pending_;
    pending_.clear();
    add(std::move(mk));
  }
  pending_.clear();
  update();
}

void MaskCanvas::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const QColor pu = ui::ThemeManager::instance().color(u"pu");
  p.setFont(ui::uiFont(m::kTextSm));
  for (const Mask& mk : masks_) {
    const bool on = mk.id == selected_;
    const QPolygonF poly = polygonPx(mk);
    p.setBrush(ui::videoColor(u"vov"));
    p.setPen(QPen(pu, on ? 3 : 2));
    p.drawPolygon(poly);
    p.setPen(ui::videoColor(u"vtx"));
    // 영상 위에는 짧은 이름("마스크 1 · 인접 주택 창문" → "마스크 1") — 긴 설명은 오른쪽 목록에
    p.drawText(poly.boundingRect(), Qt::AlignCenter, mk.name.section(QStringLiteral(" · "), 0, 0));
  }
  // 그리는 중 = 점선
  QPen dash(pu, 2, Qt::DashLine);
  p.setBrush(Qt::NoBrush);
  p.setPen(dash);
  if (dragging_) {
    // 와이어프레임: 점선 상자 + 가운데 "그리는 중"(상자가 글자보다 클 때)
    const QRectF r = QRectF(px(drag_from_), px(drag_to_)).normalized();
    p.drawRect(r);
    if (r.width() > 64 && r.height() > 24) {
      p.setPen(pu.lighter(140));
      p.drawText(r, Qt::AlignCenter, QStringLiteral("그리는 중"));
      p.setPen(dash);
    }
  }
  if (!pending_.empty()) {
    QPolygonF line;
    for (const QPointF& pt : pending_) line << px(pt);
    line << px(hover_);
    p.drawPolyline(line);
    p.setBrush(pu);
    p.setPen(Qt::NoPen);
    for (const QPointF& pt : pending_) p.drawEllipse(px(pt), 3, 3);
  }
}

void MaskCanvas::mousePressEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) return;
  setFocus(Qt::MouseFocusReason);
  const QPointF pos = e->position();
  if (tool_ == Tool::Select || read_only_) {
    // 위에 그린 것부터
    for (auto it = masks_.rbegin(); it != masks_.rend(); ++it)
      if (polygonPx(*it).containsPoint(pos, Qt::OddEvenFill)) return select(it->id);
    return select(QString());
  }
  if (tool_ == Tool::Rect) {
    dragging_ = true;
    drag_from_ = drag_to_ = norm(pos);
    return update();
  }
  if (pending_.size() >= 3 && QLineF(px(pending_.front()), pos).length() <= kCloseRadius) return closePolygon();
  pending_.push_back(norm(pos));
  hover_ = norm(pos);
  update();
}

void MaskCanvas::mouseMoveEvent(QMouseEvent* e) {
  if (dragging_) drag_to_ = norm(e->position());
  if (!pending_.empty()) hover_ = norm(e->position());
  if (dragging_ || !pending_.empty()) update();
}

void MaskCanvas::mouseReleaseEvent(QMouseEvent* e) {
  if (!dragging_ || e->button() != Qt::LeftButton) return;
  dragging_ = false;
  drag_to_ = norm(e->position());
  const QPointF a = px(drag_from_), b = px(drag_to_);
  if (QLineF(a, b).length() < kMinDrag) {
    const double h = kDefaultRect / 2;
    const double cx = std::clamp(drag_from_.x(), h, 1 - h), cy = std::clamp(drag_from_.y(), h, 1 - h);
    add(rectMask({}, {}, {cx - h, cy - h}, {cx + h, cy + h}));
  } else {
    add(rectMask({}, {}, drag_from_, drag_to_));
  }
}

void MaskCanvas::mouseDoubleClickEvent(QMouseEvent* e) {
  if (tool_ != Tool::Polygon || read_only_) return QWidget::mouseDoubleClickEvent(e);
  // 두 번 누름의 첫 누름이 이미 점을 하나 더했다 — 같은 자리 점은 버리고 닫는다
  if (pending_.size() >= 2 && QLineF(px(pending_.back()), px(pending_[pending_.size() - 2])).length() < kMinDrag)
    pending_.pop_back();
  closePolygon();
}

void MaskCanvas::keyPressEvent(QKeyEvent* e) {
  if (e->key() == Qt::Key_Escape && (!pending_.empty() || dragging_)) {
    pending_.clear();
    dragging_ = false;
    return update();
  }
  if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && !pending_.empty()) return closePolygon();
  if (e->key() == Qt::Key_Delete && removeSelected()) return;
  QWidget::keyPressEvent(e);
}

}  // namespace nvr::client::screens::camera_settings
