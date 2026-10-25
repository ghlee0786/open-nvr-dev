#include "screens/emap/emap_canvas.h"

#include <algorithm>
#include <cmath>

#include <QApplication>
#include <QDateTime>
#include <QDrag>
#include <QDragEnterEvent>
#include <QFontMetrics>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QWheelEvent>

#include "layout/mime.h"
#include "ui/icons.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::emap {

namespace m = ui::metrics;

namespace {

constexpr int kDot = 14;          // 원 반지름(캔버스 28px 원)
constexpr int kBlinkMs = 500;     // 1초 주기(캔버스 emblink 1s steps)

QColor tok(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

QColor ringColor(Status s) {
  switch (s) {
    case Status::Event: return tok("ev");
    case Status::Offline:
    case Status::Alarm: return tok("rec");
    case Status::Ok: break;
  }
  return tok("ok");
}

QColor textColor(Status s) {
  switch (s) {
    case Status::Event: return tok("evt");
    case Status::Offline:
    case Status::Alarm: return tok("rect");
    case Status::Ok: break;
  }
  return tok("tx2");
}

bool attention(Status s) { return s == Status::Event || s == Status::Alarm; }

}  // namespace

EmapCanvas::EmapCanvas(QWidget* parent) : QWidget(parent), blink_timer_(new QTimer(this)) {
  setObjectName(QStringLiteral("S17-01"));
  setAccessibleName(QStringLiteral("평면도"));
  setMouseTracking(true);
  setAcceptDrops(true);
  setFocusPolicy(Qt::StrongFocus);
  setMinimumSize(320, 240);
  blink_timer_->setInterval(kBlinkMs);
  connect(blink_timer_, &QTimer::timeout, this, [this] {
    phase_ = !phase_;
    refreshTimer();  // 10초가 지난 카메라는 멈춘다(고리는 남는다)
    update();
  });
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
  refreshProps();
}

void EmapCanvas::setPlanImage(const QImage& image) {
  image_ = image;
  refreshProps();
  update();
}

void EmapCanvas::setPins(const QList<Pin>& pins) {
  pins_ = pins;
  // 이벤트 · 알람을 처음 본 시각 — 깜박임은 그때부터 10초
  QMap<QString, qint64> since;
  for (const Pin& p : pins_)
    if (attention(p.status)) since.insert(p.id, attention_since_.value(p.id, nowMs()));
  attention_since_ = since;
  refreshProps();
  refreshTimer();
  update();
}

void EmapCanvas::setSpots(const QList<Spot>& spots) {
  spots_ = spots;
  refreshProps();
  update();
}

void EmapCanvas::setSelected(const QString& camera) {
  selected_ = camera;
  setProperty("selectedCamera", camera);
  update();
}

void EmapCanvas::setEditing(bool on) {
  editing_ = on;
  setProperty("editing", on);
  if (!on) setDrawMode(false);
  update();
}

void EmapCanvas::setDrawMode(bool on) {
  draw_ = on && editing_;
  draw_rect_.reset();
  setProperty("drawMode", draw_);
  setCursor(draw_ ? Qt::CrossCursor : Qt::ArrowCursor);
  update();
}

void EmapCanvas::setShowCones(bool on) {
  cones_ = on;
  setProperty("showCones", on);
  update();
}

void EmapCanvas::setBlinkEnabled(bool on) {
  blink_ = on;
  refreshTimer();
  update();
}

void EmapCanvas::setReducedMotion(bool on) {
  reduced_ = on;
  refreshTimer();
  update();
}

qint64 EmapCanvas::nowMs() const { return clock_ ? clock_() : QDateTime::currentMSecsSinceEpoch(); }

bool EmapCanvas::pinBlinks(const Pin& pin) const {
  if (!blink_ || reduced_ || !attention(pin.status)) return false;
  return nowMs() - attention_since_.value(pin.id, nowMs()) < kBlinkLimitMs;
}

bool EmapCanvas::blinking() const {
  return std::any_of(pins_.begin(), pins_.end(), [this](const Pin& p) { return pinBlinks(p); });
}

void EmapCanvas::setZoom(double zoom) {
  zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
  if (qFuzzyCompare(zoom, zoom_)) return;
  zoom_ = zoom;
  refreshProps();
  update();
  emit zoomChanged(zoom_);
}

void EmapCanvas::refreshTimer() {
  const bool on = blinking();
  if (on && !blink_timer_->isActive()) blink_timer_->start();
  if (!on) {
    blink_timer_->stop();
    phase_ = true;
  }
  setProperty("blinking", on);
}

void EmapCanvas::refreshProps() {
  QStringList states;
  for (const Pin& p : pins_) states << p.id + QLatin1Char('=') + statusId(p.status);
  setProperty("cameraStates", states);
  setProperty("hasPlanImage", !image_.isNull());
  setProperty("hotspotCount", int(spots_.size()));
  setProperty("buildingView", std::any_of(spots_.begin(), spots_.end(), [](const Spot& s) { return s.building; }));
  setProperty("zoom", zoom_);
}

// ---------------------------------------------------------------- 좌표

QRectF EmapCanvas::planRect() const {
  // 지도 틀 안쪽 전체(1px 테두리 안). 평면도가 있으면 그 비율로 가운데 맞춤 — 없으면 틀 전체가 판이다.
  const QRectF area = QRectF(rect()).adjusted(1, 1, -1, -1);
  const double aspect = image_.isNull() ? area.width() / std::max(1.0, area.height())
                                        : double(image_.width()) / std::max(1, image_.height());
  QSizeF size(area.width(), area.width() / aspect);
  if (size.height() > area.height()) size = QSizeF(area.height() * aspect, area.height());
  size *= zoom_;
  return QRectF(area.center().x() - size.width() / 2, area.center().y() - size.height() / 2, size.width(),
                size.height());
}

QPointF EmapCanvas::toWidget(QPointF norm) const {
  const QRectF r = planRect();
  return {r.left() + norm.x() * r.width(), r.top() + norm.y() * r.height()};
}

QPointF EmapCanvas::toNorm(QPointF widget) const {
  const QRectF r = planRect();
  return {std::clamp((widget.x() - r.left()) / std::max(1.0, r.width()), 0.0, 1.0),
          std::clamp((widget.y() - r.top()) / std::max(1.0, r.height()), 0.0, 1.0)};
}

std::optional<QPoint> EmapCanvas::cameraCenter(const QString& camera) const {
  for (const Pin& p : pins_)
    if (p.id == camera) return toWidget(p.pos).toPoint();
  return std::nullopt;
}

std::optional<QRect> EmapCanvas::spotRect(const QString& region) const {
  const QRectF r = planRect();
  for (const Spot& s : spots_)
    if (s.hotspot.region == region) {
      const QRectF h = s.hotspot.rect;
      return QRectF(r.left() + h.x() * r.width(), r.top() + h.y() * r.height(), h.width() * r.width(),
                    h.height() * r.height())
          .toRect();
    }
  return std::nullopt;
}

const EmapCanvas::Pin* EmapCanvas::pinAt(QPointF p) const {
  // 나중에 그린 것(위)이 먼저 맞는다
  for (auto it = pins_.crbegin(); it != pins_.crend(); ++it)
    if (QLineF(toWidget(it->pos), p).length() <= kDot + 2) return &*it;
  return nullptr;
}

const EmapCanvas::Spot* EmapCanvas::spotAt(QPointF p) const {
  for (const Spot& s : spots_)
    if (auto r = spotRect(s.hotspot.region); r && r->contains(p.toPoint())) return &s;
  return nullptr;
}

// ---------------------------------------------------------------- 그리기

void EmapCanvas::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  // 지도 틀: 바깥은 앱 바탕, 안은 ch · ln 테두리 · 둥근 모서리(캔버스 border-radius 8)
  p.fillRect(rect(), tok("bg"));
  const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  QPainterPath clip;
  clip.addRoundedRect(frame, m::kRadiusLg, m::kRadiusLg);
  p.setPen(Qt::NoPen);
  p.setBrush(tok("ch"));
  p.drawPath(clip);
  p.save();
  p.setClipPath(clip);
  const QRectF plan = planRect();

  if (image_.isNull()) {
    // 평면도 없는 지도에 그릴 것(건물 상자 · 위치만 있는 카메라)이 있으면 판 전체가 도구줄 바탕(캔버스 캠퍼스 보기),
    // 없으면(판 안 상태 카드 — 불러오는 중 · 오류) 틀 바탕(ch) 그대로
    if (!pins_.isEmpty() || !spots_.isEmpty()) p.fillRect(plan, tok("tb"));
  } else {
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(plan, image_);
  }

  // 하위 지역(S17-03): 평면도 위 점선 핫스팟 · 평면도 없는 지도의 건물 상자
  for (const Spot& s : spots_) paintSpot(p, s);

  // 그리는 중인 하위 지역(편집)
  if (draw_rect_) {
    const QRectF r(toWidget(draw_rect_->topLeft()), toWidget(draw_rect_->bottomRight()));
    p.setPen(QPen(tok("ac"), 2, Qt::DashLine));
    QColor fill = tok("acb");
    fill.setAlphaF(0.4f);
    p.setBrush(fill);
    p.drawRoundedRect(r.normalized(), m::kRadiusMd, m::kRadiusMd);
  }

  // 부채꼴(방향 · 시야각) — 끊긴 카메라는 그리지 않는다. 평면도 밖으로는 그리지 않는다.
  p.save();
  p.setClipRect(plan);
  if (cones_)
    for (const Pin& pin : pins_) {
      if (!pin.cone || pin.status == Status::Offline) continue;
      const QPointF c = toWidget(drag_pos_ && dragging_ && pin.id == press_camera_ ? *drag_pos_ : pin.pos);
      const double radius = pin.cone->range * std::max(plan.width(), plan.height());
      QPainterPath path(c);
      // Qt 각도는 반시계 · 3시 기준, 지도 방향은 시계 방향
      path.arcTo(QRectF(c.x() - radius, c.y() - radius, radius * 2, radius * 2),
                 -pin.cone->dir_deg + pin.cone->fov_deg / 2, -pin.cone->fov_deg);
      path.closeSubpath();
      QColor fill = attention(pin.status) ? (pin.status == Status::Alarm ? tok("rec") : tok("ev")) : tok("ac");
      fill.setAlphaF(attention(pin.status) ? 0.26 : 0.16);
      p.setPen(Qt::NoPen);
      p.setBrush(fill);
      p.drawPath(path);
    }
  p.restore();

  // 카메라 원 · 기호 · 이름표
  const QFont number = ui::uiFont(m::kTextXs, QFont::DemiBold);
  const QFont label = ui::uiFont(m::kTextXs);
  for (const Pin& pin : pins_) {
    const bool moving = dragging_ && editing_ && pin.id == press_camera_ && drag_pos_;
    const QPointF c = toWidget(moving ? *drag_pos_ : pin.pos);
    if (pin.id == selected_) {
      p.setPen(QPen(tok("ac"), 1));
      p.setBrush(tok("acb"));
      p.drawEllipse(c, kDot + 5, kDot + 5);
    }
    // 깜박이는 고리: 깜박이지 않으면(끔 · 동작 줄이기 · 10초 지남) 늘 보인다
    if (attention(pin.status) && (!pinBlinks(pin) || phase_)) {
      p.setPen(QPen(pin.status == Status::Alarm ? tok("rec") : tok("ev"), 3));
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(c, kDot + 4, kDot + 4);
    }
    QPen ring(ringColor(pin.status), pin.status == Status::Alarm ? 3 : 2, editing_ ? Qt::DashLine : Qt::SolidLine);
    p.setPen(ring);
    p.setBrush(tok("pn"));
    p.drawEllipse(c, kDot, kDot);
    p.setFont(number);
    p.setPen(tok("tx"));
    p.drawText(QRectF(c.x() - kDot, c.y() - kDot, kDot * 2, kDot * 2), Qt::AlignCenter, QString::number(pin.number));

    // 상태 기호(색만으로 가르지 않는다) — 오른쪽 위 작은 원
    if (pin.status != Status::Ok) {
      const QRectF b(c.x() + 1, c.y() - kDot - 6, m::kIcon - 2, m::kIcon - 2);
      if (pin.status == Status::Event) {
        p.setPen(Qt::NoPen);
        p.setBrush(tok("ev"));
        p.drawEllipse(b);
        p.setPen(tok("inv"));
        p.setFont(ui::uiFont(m::kTextXs, QFont::DemiBold));
        p.drawText(b, Qt::AlignCenter, QStringLiteral("!"));
      } else {
        p.setPen(Qt::NoPen);
        p.setBrush(tok("pn"));
        p.drawEllipse(b);
        const QString icon = pin.status == Status::Alarm ? QStringLiteral("diamond-fill") : QStringLiteral("x-circle-fill");
        p.drawPixmap(b.toRect(), ui::iconPixmap(icon, int(b.width()), tok("rec"), devicePixelRatioF()));
      }
    }

    const QString text = pin.note.isEmpty() ? pin.name : pin.name + QStringLiteral(" · ") + pin.note;
    p.setFont(label);
    const QFontMetrics fm(label);
    const QRectF lr(c.x() + kDot + 4, c.y() + 6, fm.horizontalAdvance(text) + 12, fm.height() + 2);
    p.setPen(QPen(tok("ln"), 1));
    p.setBrush(tok("pn"));
    p.drawRoundedRect(lr, m::kRadiusXs, m::kRadiusXs);
    p.setPen(textColor(pin.status));
    p.drawText(lr, Qt::AlignCenter, text);
  }

  // 놓을 자리(트리에서 끌어 오는 중)
  if (drag_pos_ && !dragging_) {
    const QPointF c = toWidget(*drag_pos_);
    p.setPen(QPen(tok("ac"), 2, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(c, kDot, kDot);
  }
  p.restore();
  p.setPen(QPen(tok("ln"), 1));
  p.setBrush(Qt::NoBrush);
  p.drawPath(clip);
}

void EmapCanvas::paintSpot(QPainter& p, const Spot& s) {
  const QRectF r = *spotRect(s.hotspot.region);
  const bool ev = s.summary.events > 0;
  const QFont title = ui::uiFont(s.building ? m::kTextBody + 1 : m::kTextBody, QFont::DemiBold);
  const QFont meta = ui::uiFont(s.building ? m::kTextSm : m::kTextXs);
  const int th = QFontMetrics(title).height(), mh = QFontMetrics(meta).height(), gap = m::kSpaceXs;
  if (s.building) {
    // 건물 상자(캔버스 캠퍼스 보기): 실선 2px(이벤트면 ev) · pn 바탕 · 이름 / 카메라 n / ! 이벤트 n
    p.setPen(QPen(ev ? tok("ev") : tok("ln3"), 2));
    p.setBrush(tok("pn"));
    p.drawRoundedRect(r, m::kRadiusMd, m::kRadiusMd);
    const int lines = ev ? 3 : 2;
    const double h = th + mh * (lines - 1) + gap * (lines - 1);
    QRectF line(r.left(), r.center().y() - h / 2, r.width(), th);
    p.setFont(title);
    p.setPen(tok("tx"));
    p.drawText(line, Qt::AlignCenter, s.name);
    line = QRectF(r.left(), line.bottom() + gap, r.width(), mh);
    p.setFont(meta);
    p.setPen(tok("tx3"));
    const QString camText = QStringLiteral("카메라 %1").arg(s.summary.cameras);
    p.drawText(line, Qt::AlignCenter,
               QFontMetrics(meta).elidedText(s.detail.isEmpty() ? camText : camText + QStringLiteral(" · ") + s.detail,
                                             Qt::ElideRight, int(r.width()) - 2 * m::kSpaceMd));
    if (ev) {
      line.translate(0, mh + gap);
      p.setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
      p.setPen(tok("evt"));
      p.drawText(line, Qt::AlignCenter, QStringLiteral("! 이벤트 %1").arg(s.summary.events));
    }
    return;
  }
  // 핫스팟: 점선 2px ac(이벤트면 ev) · 투명 · "이름 ›" ac / "카메라 n · 이벤트 n" tx3
  p.setPen(QPen(ev ? tok("ev") : tok("ac"), 2, Qt::DashLine));
  p.setBrush(Qt::NoBrush);
  p.drawRoundedRect(r, m::kRadiusMd, m::kRadiusMd);
  const QRectF tr(r.left(), r.center().y() - (th + mh + gap) / 2.0, r.width(), th);
  p.setFont(title);
  p.setPen(tok("ac"));
  p.drawText(tr, Qt::AlignCenter, s.name + QStringLiteral(" ›"));
  p.setFont(meta);
  p.setPen(ev ? tok("evt") : tok("tx3"));
  p.drawText(tr.translated(0, th + gap), Qt::AlignCenter,
             QStringLiteral("카메라 %1 · 이벤트 %2").arg(s.summary.cameras).arg(s.summary.events));
}

// ---------------------------------------------------------------- 마우스 · 끌어 놓기

void EmapCanvas::mousePressEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) return QWidget::mousePressEvent(e);
  setFocus(Qt::MouseFocusReason);
  if (draw_) {  // 하위 지역 그리기 — 누른 자리부터
    const QPointF n = toNorm(e->position());
    draw_rect_ = QRectF(n, n);
    press_camera_.clear();
    e->accept();
    update();
    return;
  }
  const Pin* pin = pinAt(e->position());
  press_camera_ = pin ? pin->id : QString();
  press_pos_ = e->position();
  dragging_ = false;
  drag_pos_.reset();
  e->accept();
}

void EmapCanvas::mouseMoveEvent(QMouseEvent* e) {
  if (draw_ && draw_rect_ && (e->buttons() & Qt::LeftButton)) {
    draw_rect_->setBottomRight(toNorm(e->position()));
    update();
    return;
  }
  if (!(e->buttons() & Qt::LeftButton) || press_camera_.isEmpty()) return QWidget::mouseMoveEvent(e);
  if (!dragging_ && QLineF(press_pos_, e->position()).length() < QApplication::startDragDistance()) return;
  if (editing_) {
    dragging_ = true;
    drag_pos_ = toNorm(e->position());
    update();
    return;
  }
  // 보기: 그리드 칸으로 끌어 놓기(S17-04) — 그리드가 받는 카메라 MIME
  const QString camera = press_camera_;
  press_camera_.clear();
  auto* drag = new QDrag(this);
  drag->setMimeData(layout::makeCameraMime({camera}));
  drag->exec(Qt::CopyAction);
}

void EmapCanvas::mouseReleaseEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) return QWidget::mouseReleaseEvent(e);
  if (draw_ && draw_rect_) {
    draw_rect_->setBottomRight(toNorm(e->position()));
    const QRectF r = draw_rect_->normalized();
    draw_rect_.reset();
    update();
    // 너무 작은 영역(클릭)은 버린다 — 판의 2% 미만
    if (r.width() >= 0.02 && r.height() >= 0.02) emit hotspotDrawn(r);
    return;
  }
  const QString camera = press_camera_;
  const bool moved = dragging_;
  const std::optional<QPointF> pos = drag_pos_;
  press_camera_.clear();
  dragging_ = false;
  drag_pos_.reset();
  if (moved && pos) {
    emit cameraMoved(camera, *pos);
  } else if (!camera.isEmpty()) {
    emit cameraClicked(camera);
  } else if (const Spot* s = spotAt(e->position()); s && !editing_) {
    // 받는 쪽이 지도를 바꾸며 spots_ 를 다시 채우므로 복사해 보낸다
    const QString region = s->hotspot.region;
    emit hotspotClicked(region);
  } else {
    emit backgroundClicked();
  }
  update();
}

void EmapCanvas::wheelEvent(QWheelEvent* e) {
  const int steps = e->angleDelta().y() / 120;
  if (steps == 0) return QWidget::wheelEvent(e);
  setZoom(zoom_ + kZoomStep * steps);
  e->accept();
}

void EmapCanvas::dragEnterEvent(QDragEnterEvent* e) {
  if (editing_ && layout::parseCameraMime(e->mimeData())) {
    drag_pos_ = toNorm(e->position());
    e->acceptProposedAction();
    update();
  } else {
    e->ignore();
  }
}

void EmapCanvas::dragMoveEvent(QDragMoveEvent* e) {
  if (!editing_ || !layout::parseCameraMime(e->mimeData())) return e->ignore();
  drag_pos_ = toNorm(e->position());
  e->acceptProposedAction();
  update();
}

void EmapCanvas::dragLeaveEvent(QDragLeaveEvent*) {
  drag_pos_.reset();
  update();
}

void EmapCanvas::dropEvent(QDropEvent* e) {
  drag_pos_.reset();
  update();
  const auto cams = layout::parseCameraMime(e->mimeData());
  if (!editing_ || !cams) return e->ignore();
  e->acceptProposedAction();
  emit camerasDropped(*cams, toNorm(e->position()));
}

}  // namespace nvr::client::screens::emap
