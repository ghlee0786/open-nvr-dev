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
#include <QtMath>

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

// 부채꼴 모양 — 캔버스 SVG(M10 45 L130 5 L130 85 Z)와 같은 이등변 삼각형: 꼭짓점 = 카메라, 축 길이 = 거리,
// 먼 변은 축에 수직. 시야각이 넓으면(150° 이상 — 어안 · 파노라마) 삼각형이 끝없이 넓어지므로 호(부채꼴)로 그린다.
constexpr double kTriangleMaxFov = 150;
constexpr int kHandle = 5;     // 편집 손잡이 반지름
constexpr int kHandleHit = 9;  // 손잡이 누름 판정

struct ConeGeom {
  QPointF tip, left, right;  // 축 끝(방향 · 거리 손잡이) · 양옆(시야각 손잡이)
};

ConeGeom coneGeom(QPointF c, const Cone& cone, double length) {
  const double a = qDegreesToRadians(cone.dir_deg), half = qDegreesToRadians(cone.fov_deg / 2);
  const QPointF axis(std::cos(a), std::sin(a)), perp(-std::sin(a), std::cos(a));
  ConeGeom g;
  g.tip = c + axis * length;
  if (cone.fov_deg < kTriangleMaxFov) {
    const double w = length * std::tan(half);
    g.left = g.tip - perp * w;
    g.right = g.tip + perp * w;
  } else {
    g.left = c + QPointF(std::cos(a - half), std::sin(a - half)) * length;
    g.right = c + QPointF(std::cos(a + half), std::sin(a + half)) * length;
  }
  return g;
}

QPainterPath conePath(QPointF c, const Cone& cone, double length) {
  QPainterPath path(c);
  if (cone.fov_deg < kTriangleMaxFov) {
    const ConeGeom g = coneGeom(c, cone, length);
    path.lineTo(g.left);
    path.lineTo(g.right);
  } else {
    // Qt 각도는 반시계 · 3시 기준, 지도 방향은 시계 방향
    path.arcTo(QRectF(c.x() - length, c.y() - length, length * 2, length * 2), -cone.dir_deg + cone.fov_deg / 2,
               -cone.fov_deg);
  }
  path.closeSubpath();
  return path;
}

// 상태 기호 아이콘 + 글 한 줄(이름표 · 건물 상자). 왼쪽 위 = at, 높이 = h. 그린 폭을 돌려준다.
double drawIconText(QPainter& p, QPointF at, double h, const QString& icon, const QString& text, const QFont& font,
                    const QColor& color, qreal dpr) {
  const QFontMetrics fm(font);
  double x = at.x();
  if (!icon.isEmpty()) {
    const int px = m::kIconXs;
    p.drawPixmap(QRectF(x, at.y() + (h - px) / 2.0, px, px).toRect(), ui::iconPixmap(icon, px, color, dpr));
    x += px + m::kSpace2xs + 1;
  }
  p.setFont(font);
  p.setPen(color);
  p.drawText(QRectF(x, at.y(), fm.horizontalAdvance(text) + 1, h), Qt::AlignLeft | Qt::AlignVCenter, text);
  return x + fm.horizontalAdvance(text) - at.x();
}

double iconTextWidth(const QString& icon, const QString& text, const QFont& font) {
  return (icon.isEmpty() ? 0 : m::kIconXs + m::kSpace2xs + 1) + QFontMetrics(font).horizontalAdvance(text);
}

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

double EmapCanvas::coneLength(const Cone& cone) const {
  const QRectF plan = planRect();
  return cone.range * std::max(plan.width(), plan.height());
}

std::optional<QPoint> EmapCanvas::coneHandle(const QString& camera, ConeHandle which) const {
  for (const Pin& p : pins_) {
    if (p.id != camera || !p.cone) continue;
    const ConeGeom g = coneGeom(toWidget(p.pos), *p.cone, coneLength(*p.cone));
    return (which == ConeHandle::Tip ? g.tip : which == ConeHandle::Left ? g.left : g.right).toPoint();
  }
  return std::nullopt;
}

std::optional<EmapCanvas::ConeHandle> EmapCanvas::handleAt(QPointF at) const {
  // 손잡이는 편집 중 · 시야각 켬 · 고른 카메라에만(그린 것과 같은 조건)
  if (!editing_ || !cones_ || selected_.isEmpty()) return std::nullopt;
  for (const Pin& p : pins_) {
    if (p.id != selected_ || !p.cone || p.status == Status::Offline) continue;
    for (ConeHandle h : {ConeHandle::Tip, ConeHandle::Left, ConeHandle::Right})
      if (auto pt = coneHandle(p.id, h); pt && QLineF(QPointF(*pt), at).length() <= kHandleHit) return h;
  }
  return std::nullopt;
}

void EmapCanvas::dragHandle(QPointF at) {
  for (Pin& p : pins_) {
    if (p.id != selected_ || !p.cone) continue;
    const QPointF v = at - toWidget(p.pos);
    const double ang = std::fmod(qRadiansToDegrees(std::atan2(v.y(), v.x())) + 360.0, 360.0);
    Cone cone = *p.cone;
    if (*handle_ == ConeHandle::Tip) {
      // 끝: 방향 = 카메라 → 손잡이, 거리 = 판 긴 변에 대한 비율(1% 단위 — 편집 칸과 같은 걸음)
      const QRectF plan = planRect();
      cone.dir_deg = std::fmod(std::round(ang), 360.0);
      cone.range = std::clamp(std::round(std::hypot(v.x(), v.y()) / std::max(1.0, std::max(plan.width(), plan.height())) *
                                         100.0) / 100.0,
                              0.01, 1.0);
    } else {
      // 양옆: 시야각 = 방향과 이루는 각의 두 배(5° ~ 360°)
      cone.fov_deg = std::clamp(std::round(2.0 * std::abs(std::remainder(ang - cone.dir_deg, 360.0))), 5.0, 360.0);
    }
    if (cone == *p.cone) return;
    p.cone = cone;
    update();
    emit coneEdited(p.id, cone);
    return;
  }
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
      QColor fill = attention(pin.status) ? (pin.status == Status::Alarm ? tok("rec") : tok("ev")) : tok("ac");
      fill.setAlphaF(attention(pin.status) ? 0.26 : 0.16);
      p.setPen(Qt::NoPen);
      p.setBrush(fill);
      p.drawPath(conePath(c, *pin.cone, coneLength(*pin.cone)));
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

    // 상태 배지(색만으로 가르지 않는다) — 캔버스 자리(가운데에서 +8, −20) 14px 원: 상태색 바탕 + inv 기호 아이콘
    // (이벤트 flag · 끊김 x · 알람 diamond — 범례 · 목록 · 이름표 · 미리보기와 같은 기호)
    if (pin.status != Status::Ok) {
      const QRectF b(c.x() + 8, c.y() - 20, m::kIcon - 2, m::kIcon - 2);
      p.setPen(Qt::NoPen);
      p.setBrush(pin.status == Status::Event ? tok("ev") : tok("rec"));
      p.drawEllipse(b);
      if (pin.status == Status::Offline) {
        // ✕: 작은 원 안에서는 x 아이콘(Regular) 선이 너무 가늘어 2px 선 두 개로 그린다
        const double r = 3;
        p.setPen(QPen(tok("inv"), 2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(b.center() + QPointF(-r, -r), b.center() + QPointF(r, r));
        p.drawLine(b.center() + QPointF(-r, r), b.center() + QPointF(r, -r));
      } else {
        const int px = int(b.width()) - 6;
        p.drawPixmap(QRectF(b.center().x() - px / 2.0, b.center().y() - px / 2.0, px, px).toRect(),
                     ui::iconPixmap(statusIconName(pin.status), px, tok("inv"), devicePixelRatioF()));
      }
    }

    // 이름표: "이름 · [기호] 상태"(캔버스 "로비 DomeCam1 · ! 모션 14:32:07" · "DomeCam3 · ✕ 끊김")
    const QFontMetrics fm(label);
    const QString head = pin.note.isEmpty() ? pin.name : pin.name + QStringLiteral(" · ");
    const QString icon = pin.note.isEmpty() || pin.status == Status::Ok ? QString() : statusIconName(pin.status);
    const double w = fm.horizontalAdvance(head) + (pin.note.isEmpty() ? 0 : iconTextWidth(icon, pin.note, label));
    const QRectF lr(c.x() + kDot + 4, c.y() + 8, w + 12, fm.height() + 2);
    p.setPen(QPen(tok("ln"), 1));
    p.setBrush(tok("pn"));
    p.drawRoundedRect(lr, m::kRadiusXs, m::kRadiusXs);
    const double x = lr.left() + 6 + drawIconText(p, QPointF(lr.left() + 6, lr.top()), lr.height(), QString(), head, label,
                                                  textColor(pin.status), devicePixelRatioF());
    if (!pin.note.isEmpty())
      drawIconText(p, QPointF(x, lr.top()), lr.height(), icon, pin.note, label, textColor(pin.status), devicePixelRatioF());
  }

  // 편집 손잡이(S17-05): 고른 카메라의 부채꼴 끝 = 방향 · 거리, 양옆 = 시야각
  if (editing_ && cones_)
    for (const Pin& pin : pins_) {
      if (pin.id != selected_ || !pin.cone || pin.status == Status::Offline) continue;
      const ConeGeom g = coneGeom(toWidget(pin.pos), *pin.cone, coneLength(*pin.cone));
      p.setPen(QPen(tok("ac"), 2));
      p.setBrush(tok("pn"));
      for (const QPointF& h : {g.tip, g.left, g.right}) p.drawEllipse(h, kHandle, kHandle);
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
      // 캔버스 "! 이벤트 n" — 기호는 이벤트 아이콘(목록 · 범례와 같은 flag)
      line.translate(0, mh + gap);
      const QFont evFont = ui::uiFont(m::kTextSm, QFont::DemiBold);
      const QString text = QStringLiteral("이벤트 %1").arg(s.summary.events);
      const QString icon = statusIconName(Status::Event);
      const double w = iconTextWidth(icon, text, evFont);
      drawIconText(p, QPointF(line.center().x() - w / 2, line.top()), line.height(), icon, text, evFont, tok("evt"),
                   devicePixelRatioF());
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
  if (auto h = handleAt(e->position())) {  // 부채꼴 손잡이(편집)
    handle_ = h;
    press_camera_.clear();
    e->accept();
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
  if (handle_ && (e->buttons() & Qt::LeftButton)) {
    dragHandle(e->position());
    return;
  }
  if (!(e->buttons() & Qt::LeftButton)) {
    // 손잡이 위에서는 끌 수 있다는 커서
    if (!draw_) setCursor(handleAt(e->position()) ? Qt::SizeAllCursor : Qt::ArrowCursor);
    return QWidget::mouseMoveEvent(e);
  }
  if (press_camera_.isEmpty()) return QWidget::mouseMoveEvent(e);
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
  if (handle_) {
    dragHandle(e->position());
    handle_.reset();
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
