#include "timeline/timeline_widget.h"

#include <algorithm>
#include <cmath>

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "ui/icons.h"
#include "ui/kit/format_time.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::timeline {

namespace m = ui::metrics;

namespace {

constexpr int kDragThreshold = 3;  // 이만큼 움직여야 클릭이 아니라 끌기
constexpr int kPlayheadGrab = 4;
constexpr int kFlagGrab = 5;
// 레인 안 세로 위치(캔버스 값): 막대 15~27 · 바탕 줄 19~23 · 깃발 4~30
constexpr int kBarTop = 15, kBarHeight = 12, kBaseTop = 19, kBaseHeight = 4, kFlagTop = 4, kFlagHeight = 26;

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

QColor severityColor(const QString& severity) {
  switch (severityRank(severity)) {
    case 3: return token("rec");
    case 2: return token("ev");
    default: return token("ac");
  }
}

QColor severityTextColor(const QString& severity) {
  switch (severityRank(severity)) {
    case 3: return token("rect");
    case 2: return token("evt");
    default: return token("ac");
  }
}

QString spanName(SpanKind kind) {
  switch (kind) {
    case SpanKind::Continuous: return QStringLiteral("연속 녹화");
    case SpanKind::Event: return QStringLiteral("이벤트 녹화");
    case SpanKind::Gap: return QStringLiteral("녹화 공백");
  }
  return {};
}

}  // namespace

class TimelineCanvas : public QWidget {
 public:
  explicit TimelineCanvas(TimelineWidget* owner) : QWidget(owner), w_(owner) {
    setObjectName(QStringLiteral("timelineCanvas"));
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }

  void relayout() { setFixedHeight(TimelineWidget::kRulerHeight + w_->lanes_.size() * TimelineWidget::kLaneHeight + TimelineWidget::kBottomPad); }

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  bool event(QEvent* e) override;

 private:
  enum class Drag { None, Playhead, Select, Flag };

  qint64 clampToWindow(qint64 t) const {
    const Window win = w_->window();
    return std::clamp(t, win.from_us, win.to_us);
  }
  int laneAt(int y) const {
    if (y < TimelineWidget::kRulerHeight) return -1;
    const int i = (y - TimelineWidget::kRulerHeight) / TimelineWidget::kLaneHeight;
    return i < w_->lanes_.size() ? i : -1;
  }
  // 깃발 묶음 · 레인 번호(없으면 -1)
  int flagAt(const QPoint& p, FlagCluster* out) const {
    const int lane = laneAt(p.y());
    if (lane < 0) return -1;
    const int top = TimelineWidget::kRulerHeight + lane * TimelineWidget::kLaneHeight;
    if (p.y() < top + kFlagTop - 2 || p.y() > top + kFlagTop + kFlagHeight) return -1;
    for (const auto& c : w_->clustersForLane(lane))
      if (std::abs(p.x() - c.x) <= kFlagGrab) {
        *out = c;
        return lane;
      }
    return -1;
  }
  void paintLane(QPainter& p, int lane, const QRect& area);
  void paintHatch(QPainter& p, const QRectF& r);

  TimelineWidget* w_;
  Drag drag_ = Drag::None;
  QPoint press_;
  bool moved_ = false;
  FlagCluster pressed_flag_;
};

void TimelineCanvas::paintHatch(QPainter& p, const QRectF& r) {
  // 녹화 공백(장애 공백) = 의미 색 rec 의 빗금 + rec 테두리(캔버스 Playback · 디자인 시스템 3절). 회색 빗금(스케줄 외)과
  // 헷갈리지 않게 색과 무늬를 함께 쓰고, 자리가 되면 ⚠ 아이콘 + "장애 공백" 글자를 얹는다(색만으로 말하지 않는다).
  p.save();
  p.setClipRect(r);
  p.fillRect(r, token("hatch1"));
  p.setPen(QPen(token("rec"), 2));
  const double h = r.height();
  for (double x = r.left() - h; x < r.right() + h; x += 5) p.drawLine(QPointF(x, r.bottom()), QPointF(x + h, r.top()));
  p.restore();
  p.setPen(token("rec"));
  p.setBrush(Qt::NoBrush);
  p.drawRect(r.adjusted(0.5, 0.5, -0.5, -0.5));

  const QString label = QStringLiteral("장애 공백");
  QFont f = ui::uiFont(m::kTextXs, QFont::DemiBold);
  const QFontMetrics fm(f);
  const int need = m::kSpaceXs + m::kIconXs + m::kSpace2xs + fm.horizontalAdvance(label) + m::kSpaceXs;
  if (r.width() < need) return;
  // 글자가 빗금 위에서 읽히게 글자 자리만 바탕(hatch1)으로 덮는다
  const QRectF box(r.left() + 1, r.top() + 1, need, r.height() - 2);
  p.fillRect(box, token("hatch1"));
  const qreal dpr = p.device()->devicePixelRatioF();
  p.drawPixmap(QPointF(box.left() + m::kSpaceXs, box.center().y() - m::kIconXs / 2.0),
               ui::iconPixmap(QStringLiteral("warning"), m::kIconXs, token("rect"), dpr));
  p.setFont(f);
  p.setPen(token("rect"));
  p.drawText(box.adjusted(m::kSpaceXs + m::kIconXs + m::kSpace2xs, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, label);
}

void TimelineCanvas::paintLane(QPainter& p, int lane, const QRect& area) {
  const Lane& ln = w_->lanes_[lane];
  const int top = TimelineWidget::kRulerHeight + lane * TimelineWidget::kLaneHeight;
  const Window win = w_->window();

  p.setPen(token("tx"));
  p.setFont(ui::uiFont(m::kTextSm));
  const QRect label(m::kSpaceMd, top, TimelineWidget::kLabelWidth - 2 * m::kSpaceMd, TimelineWidget::kLaneHeight);
  p.drawText(label, Qt::AlignVCenter | Qt::AlignLeft,
             p.fontMetrics().elidedText(ln.label.isEmpty() ? ln.camera : ln.label, Qt::ElideRight, label.width()));

  p.fillRect(QRectF(area.left(), top + kBaseTop, area.width(), kBaseHeight), token("rs"));
  for (const auto& s : ln.spans) {
    if (s.e <= win.from_us || s.s >= win.to_us) continue;
    const double l = std::max(w_->xForTime(s.s), double(area.left()));
    const double r = std::min(w_->xForTime(s.e), double(area.right() + 1));
    const QRectF bar(l, top + kBarTop, std::max(r - l, 1.0), kBarHeight);
    if (s.kind == SpanKind::Gap) {
      paintHatch(p, bar);
      continue;
    }
    p.setPen(Qt::NoPen);
    p.setBrush(token(s.kind == SpanKind::Event ? "laneev" : "lane"));
    p.drawRoundedRect(bar, 2, 2);
  }

  QFont count = ui::uiFont(m::kTextXs, QFont::DemiBold);
  ui::setTabularNumbers(count);
  p.setFont(count);
  for (const auto& c : w_->clustersForLane(lane)) {
    const QColor col = severityColor(c.severity);
    const double x = std::round(c.x) + 0.5, y = top + kFlagTop;
    p.setPen(QPen(col, 1));
    p.drawLine(QPointF(x, y), QPointF(x, y + kFlagHeight));
    p.setPen(Qt::NoPen);
    p.setBrush(col);
    // 머리 모양으로 심각도를 가른다(색만으로 구분하지 않는다): ◆ 심각 · ▲ 주의 · ● 정보
    switch (severityRank(c.severity)) {
      case 3: {
        QPainterPath d;
        d.moveTo(x, y - 1);
        d.lineTo(x + 4, y + 3);
        d.lineTo(x, y + 7);
        d.lineTo(x - 4, y + 3);
        d.closeSubpath();
        p.drawPath(d);
        break;
      }
      case 2: {
        const QPointF tri[] = {{x, y}, {x + 4, y + 7}, {x - 4, y + 7}};
        p.drawPolygon(tri, 3);
        break;
      }
      default: p.drawEllipse(QPointF(x, y + 3), 3, 3);
    }
    if (c.flags.size() > 1) {
      p.setPen(severityTextColor(c.severity));
      p.drawText(QPointF(x + 6, y + 8), QString::number(c.flags.size()));
    }
  }
}

void TimelineCanvas::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.fillRect(rect(), token("pn"));
  const QRect area = w_->laneArea();
  const Window win = w_->window();
  const int rulerBottom = TimelineWidget::kRulerHeight;

  QFont tickFont = ui::uiFont(m::kTextXs);
  ui::setTabularNumbers(tickFont);
  p.setFont(tickFont);
  for (const auto& t : ticks(win, w_->scale_, w_->zone_)) {
    const double x = std::round(w_->xForTime(t.at_us)) + 0.5;
    p.setPen(token("ln2"));
    p.drawLine(QPointF(x, 0), QPointF(x, rulerBottom));
    if (x + 4 < area.right()) {
      p.setPen(token("tx3"));
      p.drawText(QPointF(x + 4, 4 + p.fontMetrics().ascent()), t.label);
    }
  }
  p.setPen(token("ln2"));
  p.drawLine(QPointF(area.left(), rulerBottom - 0.5), QPointF(area.right() + 1, rulerBottom - 0.5));

  // 북마크: 눈금 줄 아래쪽 띠 + 레인을 가로지르는 옅은 칠
  for (const auto& b : w_->bookmarks_) {
    if (b.e < win.from_us || b.s > win.to_us) continue;
    const double l = std::max(w_->xForTime(b.s), double(area.left()));
    const double r = std::min(w_->xForTime(b.e), double(area.right() + 1));
    const double wd = std::max(r - l, 2.0);
    QColor band = token("pu");
    p.fillRect(QRectF(l, rulerBottom - 5, wd, 4), band);
    band.setAlphaF(0.12f);
    p.fillRect(QRectF(l, rulerBottom, wd, area.height()), band);
  }

  for (int i = 0; i < w_->lanes_.size(); ++i) {
    paintLane(p, i, area);
    p.setPen(token("ln"));
    const double y = rulerBottom + (i + 1) * TimelineWidget::kLaneHeight - 0.5;
    p.drawLine(QPointF(0, y), QPointF(width(), y));
  }

  const Window sel = w_->selection_;
  if (sel.span() > 0) {
    const double l = std::max(w_->xForTime(sel.from_us), double(area.left()));
    const double r = std::min(w_->xForTime(sel.to_us), double(area.right() + 1));
    QColor fill = token("ac");
    fill.setAlphaF(0.18f);
    p.fillRect(QRectF(l, 0, r - l, area.bottom() + 1), fill);
    p.setPen(QPen(token("ac"), 1));
    p.drawLine(QPointF(l + 0.5, 0), QPointF(l + 0.5, area.bottom() + 1));
    p.drawLine(QPointF(r - 0.5, 0), QPointF(r - 0.5, area.bottom() + 1));
  }

  const qint64 ph = w_->playhead_;
  if (ph > 0 && ph >= win.from_us && ph <= win.to_us) {
    const double x = w_->xForTime(ph);
    const QColor rec = token("rec");
    p.setPen(QPen(rec, 2));
    p.drawLine(QPointF(x, 0), QPointF(x, area.bottom() + 1));
    p.setPen(Qt::NoPen);
    p.setBrush(rec);
    const QPointF head[] = {{x - 5, 0}, {x + 5, 0}, {x, 7}};
    p.drawPolygon(head, 3);
  }
}

void TimelineCanvas::mousePressEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) return QWidget::mousePressEvent(e);
  const QPoint pos = e->position().toPoint();
  const QRect area = w_->laneArea();
  if (pos.x() < area.left() || pos.x() > area.right() + 1) return;
  press_ = pos;
  moved_ = false;
  const qint64 ph = w_->playhead_;
  const bool onHead = ph > 0 && std::abs(pos.x() - w_->xForTime(ph)) <= kPlayheadGrab;
  if (pos.y() < TimelineWidget::kRulerHeight || onHead) {
    drag_ = Drag::Playhead;
  } else if (flagAt(pos, &pressed_flag_) >= 0) {
    drag_ = Drag::Flag;
  } else {
    drag_ = Drag::Select;
  }
  w_->frozen_ = w_->window();
  w_->dragging_ = true;
  if (drag_ == Drag::Playhead) {
    w_->playhead_ = clampToWindow(w_->timeAtX(pos.x()));
    update();
  }
}

void TimelineCanvas::mouseMoveEvent(QMouseEvent* e) {
  const QPoint pos = e->position().toPoint();
  if (drag_ == Drag::None) return;
  if (std::abs(pos.x() - press_.x()) >= kDragThreshold) moved_ = true;
  if (drag_ == Drag::Flag && moved_) drag_ = Drag::Select;
  if (drag_ == Drag::Playhead) {
    w_->playhead_ = clampToWindow(w_->timeAtX(pos.x()));
  } else if (drag_ == Drag::Select && moved_) {
    const qint64 a = clampToWindow(w_->timeAtX(press_.x())), b = clampToWindow(w_->timeAtX(pos.x()));
    w_->selection_ = {std::min(a, b), std::max(a, b)};
  }
  update();
}

void TimelineCanvas::mouseReleaseEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton || drag_ == Drag::None) return QWidget::mouseReleaseEvent(e);
  const Drag drag = drag_;
  drag_ = Drag::None;
  const qint64 at = clampToWindow(w_->timeAtX(e->position().x()));
  w_->dragging_ = false;
  switch (drag) {
    case Drag::Playhead: {
      const qint64 target = w_->playhead_;
      update();
      emit w_->seekRequested(target);
      break;
    }
    case Drag::Flag: emit w_->flagActivated(pressed_flag_.flags.first()); break;
    case Drag::Select:
      if (moved_ && w_->selection_.span() > 0) {
        update();
        emit w_->rangeSelected(w_->selection_.from_us, w_->selection_.to_us);
      } else {
        w_->selection_ = {};
        w_->playhead_ = at;
        update();
        emit w_->seekRequested(at);
      }
      break;
    case Drag::None: break;
  }
  // 끄는 동안 바깥에서 들어온 재생 위치는 놓은 뒤에 반영한다(끌기 결과를 덮지 않게 seek 를 낸 뒤).
  if (w_->pending_playhead_ >= 0) {
    w_->playhead_ = w_->pending_playhead_;
    w_->pending_playhead_ = -1;
    update();
  }
}

void TimelineCanvas::wheelEvent(QWheelEvent* e) {
  const int dy = e->angleDelta().y();
  if (dy == 0) return QWidget::wheelEvent(e);
  w_->changeScale(zoomed(w_->scale_, dy > 0));
  e->accept();
}

bool TimelineCanvas::event(QEvent* e) {
  if (e->type() != QEvent::ToolTip) return QWidget::event(e);
  auto* he = static_cast<QHelpEvent*>(e);
  const QPoint pos = he->pos();
  const auto hm = [this](qint64 t) { return ui::kit::formatTime(t, ui::kit::TimeFormat::Time, w_->zone_); };
  QStringList lines;
  FlagCluster c;
  if (flagAt(pos, &c) >= 0) {
    constexpr int kMaxLines = 5;
    for (int i = 0; i < std::min<int>(c.flags.size(), kMaxLines); ++i) {
      const Flag& f = c.flags[i];
      lines << QStringLiteral("%1 %2 %3").arg(severitySymbol(f.severity), hm(f.at_us), f.type);
    }
    if (c.flags.size() > kMaxLines) lines << QStringLiteral("외 %1건").arg(c.flags.size() - kMaxLines);
  } else if (pos.y() < TimelineWidget::kRulerHeight) {
    const qint64 t = w_->timeAtX(pos.x());
    for (const auto& b : w_->bookmarks_)
      if (std::abs(w_->xForTime(b.s) - pos.x()) <= kFlagGrab || (t >= b.s && t <= b.e))
        lines << QStringLiteral("북마크 %1 %2").arg(b.name, hm(b.s));
  } else if (const int lane = laneAt(pos.y()); lane >= 0) {
    const qint64 t = w_->timeAtX(pos.x());
    for (const auto& s : w_->lanes_[lane].spans)
      if (t >= s.s && t < s.e) lines << QStringLiteral("%1 %2–%3").arg(spanName(s.kind), hm(s.s), hm(s.e));
  }
  if (lines.isEmpty()) {
    QToolTip::hideText();
    e->ignore();
  } else {
    QToolTip::showText(he->globalPos(), lines.join(QLatin1Char('\n')), this);
  }
  return true;
}

TimelineWidget::TimelineWidget(QWidget* parent) : QWidget(parent), buttons_(new QButtonGroup(this)) {
  setObjectName(QStringLiteral("timeline"));
  auto* box = new QVBoxLayout(this);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);

  auto* row = new QHBoxLayout;
  row->setContentsMargins(m::kSpaceMd, m::kSpaceXs, kRightPad, m::kSpaceXs);
  row->setSpacing(m::kSpace2xs);
  row->addStretch(1);
  buttons_->setExclusive(true);
  for (const Scale s : allScales()) {
    auto* b = new QToolButton(this);
    b->setText(scaleName(s));
    b->setObjectName(QStringLiteral("timelineScale-") + scaleName(s));
    b->setToolTip(QStringLiteral("배율 %1 (휠로도 바뀝니다)").arg(scaleName(s)));
    b->setCheckable(true);
    b->setAutoRaise(true);
    b->setFixedHeight(m::kControlSmall);
    buttons_->addButton(b, static_cast<int>(s));
    row->addWidget(b);
  }
  connect(buttons_, &QButtonGroup::idClicked, this, [this](int id) { changeScale(static_cast<Scale>(id)); });
  box->addLayout(row);

  canvas_ = new TimelineCanvas(this);
  canvas_->relayout();
  box->addWidget(canvas_);
  syncButtons();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, canvas_, qOverload<>(&QWidget::update));
}

void TimelineWidget::setRange(qint64 from_us, qint64 to_us) {
  from_ = from_us;
  to_ = std::max(to_us, from_us);
  canvas_->update();
}

void TimelineWidget::setScale(Scale scale) {
  scale_ = scale;
  syncButtons();
  canvas_->update();
}

void TimelineWidget::changeScale(Scale scale) {
  if (scale == scale_) return syncButtons();
  setScale(scale);
  emit scaleChanged(scale);
}

void TimelineWidget::syncButtons() {
  if (auto* b = buttons_->button(static_cast<int>(scale_))) b->setChecked(true);
}

void TimelineWidget::setLanes(const QList<Lane>& lanes) {
  lanes_ = lanes;
  canvas_->relayout();
  canvas_->update();
}

void TimelineWidget::setFlags(const QList<Flag>& flags) {
  flags_ = flags;
  canvas_->update();
}

void TimelineWidget::setBookmarks(const QList<Bookmark>& bookmarks) {
  bookmarks_ = bookmarks;
  canvas_->update();
}

void TimelineWidget::setPlayhead(qint64 at_us) {
  if (dragging_) {
    pending_playhead_ = at_us;
    return;
  }
  playhead_ = at_us;
  canvas_->update();
}

void TimelineWidget::setTimeZone(const QTimeZone& zone) {
  zone_ = zone;
  canvas_->update();
}

void TimelineWidget::clearSelection() {
  selection_ = {};
  canvas_->update();
}

Window TimelineWidget::window() const {
  if (dragging_) return frozen_;
  return visibleWindow(scale_, from_, to_, playhead_);
}

QWidget* TimelineWidget::canvas() const { return canvas_; }

QRect TimelineWidget::laneArea() const {
  return QRect(kLabelWidth, kRulerHeight, std::max(1, canvas_->width() - kLabelWidth - kRightPad),
               int(lanes_.size()) * kLaneHeight);
}

double TimelineWidget::xForTime(qint64 t) const {
  const QRect a = laneArea();
  return timeToX(t, window(), a.left(), a.width());
}

qint64 TimelineWidget::timeAtX(double x) const {
  const QRect a = laneArea();
  return xToTime(x, window(), a.left(), a.width());
}

QList<FlagCluster> TimelineWidget::clustersForLane(int lane) const {
  if (lane < 0 || lane >= lanes_.size()) return {};
  QList<Flag> mine;
  for (const auto& f : flags_)
    if (f.camera == lanes_[lane].camera) mine.push_back(f);
  const QRect a = laneArea();
  return clusterFlags(mine, window(), a.left(), a.width(), kFlagGapPx);
}

}  // namespace nvr::client::timeline
