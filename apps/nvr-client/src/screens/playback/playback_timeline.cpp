#include "screens/playback/playback_timeline.h"

#include <algorithm>
#include <cmath>

#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QWheelEvent>

#include "ui/icons.h"
#include "ui/kit/format_time.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::playback {

namespace m = ui::metrics;
using timeline::Flag;
using timeline::FlagCluster;
using timeline::Window;

namespace {

constexpr int kDragThreshold = 3;
constexpr int kPlayheadGrab = 4;
constexpr int kFlagGrab = 5;
// 레인 안 세로 위치(캔버스): 막대 15~27 · 바탕 줄 19~23 · 깃발 4~30 · 이름 위 4 · ⚠ 막대 위 13
constexpr int kBarTop = 15, kBarHeight = 12, kBaseTop = 19, kBaseHeight = 4, kFlagTop = 4, kFlagHeight = 26;
constexpr int kNameTop = 4, kNameLeft = 10, kNameWidth = 130;
constexpr double kStaleOpacity = 0.45;  // 흐린 직전 값(디자인 시스템 '비활성 45%')
constexpr double kLabelMinPct = 7.0;  // 막대 폭이 보이는 구간의 7% 를 넘으면 이름을 얹는다(캔버스 w > 7)

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

QColor sevColor(const QString& severity) {
  switch (timeline::severityRank(severity)) {
    case 3: return token("rec");
    case 2: return token("ev");
    default: return token("ac");
  }
}

// 사선 줄무늬(각도 deg — 135 = 왼쪽 아래 → 오른쪽 위로 내려가는 캔버스 repeating-linear-gradient 방향)
void stripes(QPainter& p, const QRectF& r, const QColor& c, double width, double period, double deg) {
  p.save();
  p.setClipRect(r);
  p.setPen(Qt::NoPen);
  p.setBrush(c);
  if (deg == 90) {  // 세로 줄(왼쪽 → 오른쪽으로 반복)
    for (double x = r.left(); x < r.right(); x += period) p.drawRect(QRectF(x, r.top(), width, r.height()));
  } else {
    const double h = r.height();
    const double slant = deg == 45 ? -h : h;  // 45 = 오른쪽 아래로, 135 = 오른쪽 위로
    // 줄 하나 = 평행사변형, 가로 폭 = width / sin(45°)
    const double w = width * std::sqrt(2.0), step = period * std::sqrt(2.0);
    for (double x = r.left() - std::abs(slant) - step; x < r.right() + std::abs(slant); x += step) {
      QPainterPath band;
      if (slant > 0) {
        band.moveTo(x, r.bottom());
        band.lineTo(x + w, r.bottom());
        band.lineTo(x + w + h, r.top());
        band.lineTo(x + h, r.top());
      } else {
        band.moveTo(x, r.top());
        band.lineTo(x + w, r.top());
        band.lineTo(x + w + h, r.bottom());
        band.lineTo(x + h, r.bottom());
      }
      band.closeSubpath();
      p.drawPath(band);
    }
  }
  p.restore();
}

void insetBorder(QPainter& p, const QRectF& r, const QColor& c) {
  p.setPen(QPen(c, 1));
  p.setBrush(Qt::NoBrush);
  p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
}

}  // namespace

PlaybackTimeline::PlaybackTimeline(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("S4-11"));
  setMouseTracking(true);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  relayout();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

void PlaybackTimeline::relayout() { setFixedHeight(kRulerHeight + int(lanes_.size()) * kLaneHeight + kBottomPad); }

void PlaybackTimeline::setRange(qint64 from_us, qint64 to_us) {
  from_ = from_us;
  to_ = std::max(to_us, from_us);
  update();
}

void PlaybackTimeline::setScale(Scale scale) {
  scale_ = scale;
  update();
}

void PlaybackTimeline::setLanes(const QList<Lane>& lanes) {
  lanes_ = lanes;
  relayout();
  update();
}

void PlaybackTimeline::setFlags(const QList<Flag>& flags) {
  flags_ = flags;
  update();
}

void PlaybackTimeline::setBookmarks(const QList<timeline::Bookmark>& bookmarks) {
  bookmarks_ = bookmarks;
  update();
}

void PlaybackTimeline::setPlayhead(qint64 at_us) {
  if (dragging_) {
    pending_playhead_ = at_us;
    return;
  }
  playhead_ = at_us;
  update();
}

void PlaybackTimeline::setLoading(bool loading) {
  loading_ = loading;
  update();
}

void PlaybackTimeline::setStale(bool stale) {
  stale_ = stale;
  update();
}

int PlaybackTimeline::laneRightPad() {
  QFont f = ui::monoFont(m::kTextXs);
  ui::setTabularNumbers(f);
  return std::max(kRightPad, 4 + QFontMetrics(f).horizontalAdvance(QStringLiteral("24:00")) + 1);
}

void PlaybackTimeline::setPlayheadShown(bool shown) {
  playhead_shown_ = shown;
  update();
}

bool PlaybackTimeline::playheadVisible() const {
  const Window w = window();
  return playhead_shown_ && !loading_ && playhead_ > 0 && playhead_ >= w.from_us && playhead_ <= w.to_us;
}

void PlaybackTimeline::setTimeZone(const QTimeZone& zone) {
  zone_ = zone;
  update();
}

void PlaybackTimeline::clearSelection() {
  selection_ = {};
  update();
}

Window PlaybackTimeline::window() const {
  if (dragging_) return frozen_;
  return visibleWindow(scale_, from_, to_, playhead_);
}

QRect PlaybackTimeline::laneArea() const {
  return QRect(kLabelWidth, kRulerHeight, std::max(1, width() - kLabelWidth - laneRightPad()), int(lanes_.size()) * kLaneHeight);
}

double PlaybackTimeline::xForTime(qint64 t) const {
  const QRect a = laneArea();
  return timeline::timeToX(t, window(), a.left(), a.width());
}

qint64 PlaybackTimeline::timeAtX(double x) const {
  const QRect a = laneArea();
  return timeline::xToTime(x, window(), a.left(), a.width());
}

QList<FlagCluster> PlaybackTimeline::clustersForLane(int lane) const {
  if (lane < 0 || lane >= lanes_.size() || loading_) return {};
  QList<Flag> mine;
  for (const auto& f : flags_)
    if (f.camera == lanes_[lane].camera) mine.push_back(f);
  const QRect a = laneArea();
  return timeline::clusterFlags(mine, window(), a.left(), a.width(), kFlagGapPx);
}

QList<timeline::Tick> PlaybackTimeline::ticks() const { return scaleTicks(window(), scale_, zone_); }

qint64 PlaybackTimeline::clampToWindow(qint64 t) const {
  const Window w = window();
  return std::clamp(t, w.from_us, w.to_us);
}

int PlaybackTimeline::laneAt(int y) const {
  if (y < kRulerHeight) return -1;
  const int i = (y - kRulerHeight) / kLaneHeight;
  return i < lanes_.size() ? i : -1;
}

int PlaybackTimeline::flagAt(const QPoint& p, FlagCluster* out) const {
  const int lane = laneAt(p.y());
  if (lane < 0) return -1;
  const int top = kRulerHeight + lane * kLaneHeight;
  if (p.y() < top + kFlagTop - 2 || p.y() > top + kFlagTop + kFlagHeight) return -1;
  for (const auto& c : clustersForLane(lane))
    for (const Flag& f : c.flags)
      if (std::abs(p.x() - xForTime(f.at_us)) <= kFlagGrab) {
        *out = c;
        return lane;
      }
  return -1;
}

void paintSpanFill(QPainter& p, SpanKind kind, const QRectF& bar) {
  p.save();
  switch (kind) {
    case SpanKind::Continuous:
    case SpanKind::Event:
      p.setPen(Qt::NoPen);
      p.setBrush(token(kind == SpanKind::Event ? "laneev" : "lane"));
      p.drawRoundedRect(bar, 2, 2);
      break;
    case SpanKind::Fail:  // ⚠ 장애 공백 — rec 사선(2/5) + rec 테두리
      stripes(p, bar, token("rec"), 2, 5, 135);
      insetBorder(p, bar, token("rec"));
      break;
    case SpanKind::Schedule:  // 스케줄 외 — ln3 세로 줄(1/4) + ln2 테두리
      stripes(p, bar, token("ln3"), 1, 4, 90);
      insetBorder(p, bar, token("ln2"));
      break;
    case SpanKind::Denied:  // 권한 밖 — ln3 면
      p.setPen(Qt::NoPen);
      p.setBrush(token("ln3"));
      p.drawRoundedRect(bar, 2, 2);
      break;
    case SpanKind::Elsewhere:  // 다른 노드 — acb 사선(3/6) + ac 테두리
      stripes(p, bar, token("acb"), 3, 6, 45);
      insetBorder(p, bar, token("ac"));
      break;
  }
  p.restore();
}

void PlaybackTimeline::paintSpan(QPainter& p, const Span& s, const QRectF& bar, double area_width) {
  paintSpanFill(p, s.kind, bar);
  QColor text;
  switch (s.kind) {
    case SpanKind::Continuous:
    case SpanKind::Event: return;
    case SpanKind::Fail: text = token("rect"); break;
    case SpanKind::Schedule: text = token("tx3"); break;
    case SpanKind::Denied: text = token("tx2"); break;
    case SpanKind::Elsewhere: text = token("act"); break;
  }
  if (s.kind == SpanKind::Fail) {
    // 장애 공백만 ⚠ 를 막대 왼쪽 위에(색만으로 말하지 않는다)
    const qreal dpr = devicePixelRatioF();
    p.drawPixmap(QPointF(bar.left() - 5, bar.top() - m::kIconXs - 1),
                 ui::iconPixmap(QStringLiteral("warning"), m::kIconXs, token("rect"), dpr));
  }
  if (area_width > 0 && bar.width() * 100.0 / area_width > kLabelMinPct) {
    p.setFont(ui::uiFont(m::kTextXs));
    p.setPen(text);
    const QRectF box = bar.adjusted(m::kSpaceXs, 0, -m::kSpaceXs, 0);
    p.drawText(box, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(spanKindName(s.kind), Qt::ElideRight, int(box.width())));
  }
}

void PlaybackTimeline::paintLane(QPainter& p, int lane, const QRect& area) {
  const Lane& ln = lanes_[lane];
  const int top = kRulerHeight + lane * kLaneHeight;
  const Window win = window();

  // 이름 + 녹화 모드 부제(캔버스 이름 칸: 12px · 그 아래 tx4)
  QFont name = ui::uiFont(m::kTextSm);
  p.setFont(name);
  p.setPen(token("tx"));
  const QFontMetrics nfm(name);
  const int nameH = int(std::ceil(m::kTextSm * 1.3));
  p.drawText(QRect(kNameLeft, top + kNameTop, kNameWidth, nameH), Qt::AlignLeft | Qt::AlignVCenter,
             nfm.elidedText(ln.label.isEmpty() ? ln.camera : ln.label, Qt::ElideRight, kNameWidth));
  if (!ln.mode.isEmpty() && !loading_) {
    QFont sub = ui::uiFont(m::kTextXs);
    p.setFont(sub);
    p.setPen(token("tx4"));
    p.drawText(QRect(kNameLeft, top + kNameTop + nameH, kNameWidth, int(std::ceil(m::kTextXs * 1.3))),
               Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(sub).elidedText(ln.mode, Qt::ElideRight, kNameWidth));
  }

  p.setPen(Qt::NoPen);
  p.setBrush(token("rs"));
  if (loading_)
    p.drawRoundedRect(QRectF(area.left(), top + kBarTop, area.width(), kBarHeight), 2, 2);
  else
    p.drawRoundedRect(QRectF(area.left(), top + kBaseTop, area.width(), kBaseHeight), 2, 2);
  if (loading_) return;

  // 오류 뒤 직전 값은 흐리게(막대 · 깃발)
  p.save();
  if (stale_) p.setOpacity(kStaleOpacity);
  for (const Span& s : ln.spans) {
    if (s.e <= win.from_us || s.s >= win.to_us) continue;
    const double l = std::max(xForTime(s.s), double(area.left()));
    const double r = std::min(xForTime(s.e), double(area.right() + 1));
    paintSpan(p, s, QRectF(l, top + kBarTop, std::max(r - l, minBarWidth(s.kind)), kBarHeight), area.width());
  }

  // 깃발은 하나씩 그린다(묶음 숫자 없음 — 캔버스). 같은 자리에 겹치면 겹쳐 보인다.
  QList<Flag> mine;
  for (const Flag& f : flags_)
    if (f.camera == ln.camera && f.at_us >= win.from_us && f.at_us <= win.to_us) mine.push_back(f);
  std::stable_sort(mine.begin(), mine.end(), [](const Flag& a, const Flag& b) {
    return timeline::severityRank(a.severity) < timeline::severityRank(b.severity);  // 심각한 것이 위에
  });
  for (const Flag& f : mine) {
    const QColor col = sevColor(f.severity);
    const double x = std::round(xForTime(f.at_us)) + 0.5, y = top + kFlagTop;
    p.setPen(QPen(col, 1));
    p.drawLine(QPointF(x, y), QPointF(x, y + kFlagHeight));
    p.setPen(Qt::NoPen);
    p.setBrush(col);
    switch (timeline::severityRank(f.severity)) {
      case 3: {  // ◆ 6×6 을 45° 돌린 것
        QPainterPath d;
        d.moveTo(x, y - 1.2);
        d.lineTo(x + 4.2, y + 3);
        d.lineTo(x, y + 7.2);
        d.lineTo(x - 4.2, y + 3);
        d.closeSubpath();
        p.drawPath(d);
        break;
      }
      case 2: {  // ▲ 폭 8 · 높이 7
        const QPointF tri[] = {{x, y}, {x + 4, y + 7}, {x - 4, y + 7}};
        p.drawPolygon(tri, 3);
        break;
      }
      default: p.drawEllipse(QPointF(x, y + 3), 3, 3);  // ● 6
    }
  }
  p.restore();
}

void PlaybackTimeline::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.fillRect(rect(), token("pn"));
  const QRect area = laneArea();
  const Window win = window();

  QFont tickFont = ui::monoFont(m::kTextXs);
  ui::setTabularNumbers(tickFont);
  p.setFont(tickFont);
  const QFontMetrics tfm(tickFont);
  double last_right = -1e9;  // 앞 눈금 글의 오른쪽 끝 — 겹치면 그 글은 쓰지 않는다(눈금 선은 그린다)
  for (const auto& t : ticks()) {
    const double x = std::round(xForTime(t.at_us)) + 0.5;
    p.setPen(token("ln2"));
    p.drawLine(QPointF(x, 0), QPointF(x, kRulerHeight));
    p.setPen(token("tx3"));
    const int w = tfm.horizontalAdvance(t.label);
    // 끝 눈금 글은 laneRightPad 안에 들어간다. 그보다 긴 글(10분 이하 축척 "HH:MM:SS")이 위젯을 넘으면 눈금 왼쪽에 붙이고,
    // 그래도 앞 글과 겹치면 그 글을 빼서 글자가 뭉개지지 않게 한다.
    const double tx = x + 4 + w > width() ? x - 4 - w : x + 4;
    if (tx < last_right + 6) continue;
    p.drawText(QPointF(tx, 4 + tfm.ascent()), t.label);
    last_right = tx + w;
  }
  p.setPen(token("ln2"));
  p.drawLine(QPointF(area.left(), kRulerHeight - 0.5), QPointF(area.right() + 1, kRulerHeight - 0.5));

  for (const auto& b : bookmarks_) {
    if (b.e < win.from_us || b.s > win.to_us) continue;
    const double l = std::max(xForTime(b.s), double(area.left()));
    const double r = std::min(xForTime(b.e), double(area.right() + 1));
    const double wd = std::max(r - l, 2.0);
    QColor band = token("pu");
    p.fillRect(QRectF(l, kRulerHeight - 5, wd, 4), band);
    band.setAlphaF(0.12f);
    p.fillRect(QRectF(l, kRulerHeight, wd, area.height()), band);
  }

  for (int i = 0; i < lanes_.size(); ++i) {
    paintLane(p, i, area);
    p.setPen(token("ln"));
    const double y = kRulerHeight + (i + 1) * kLaneHeight - 0.5;
    p.drawLine(QPointF(area.left(), y), QPointF(area.right() + 1, y));
  }

  if (selection_.span() > 0) {
    const double l = std::max(xForTime(selection_.from_us), double(area.left()));
    const double r = std::min(xForTime(selection_.to_us), double(area.right() + 1));
    QColor fill = token("ac");
    fill.setAlphaF(0.18f);
    p.fillRect(QRectF(l, 0, r - l, area.bottom() + 1), fill);
    p.setPen(QPen(token("ac"), 1));
    p.drawLine(QPointF(l + 0.5, 0), QPointF(l + 0.5, area.bottom() + 1));
    p.drawLine(QPointF(r - 0.5, 0), QPointF(r - 0.5, area.bottom() + 1));
  }

  if (playheadVisible()) {
    const double x = xForTime(playhead_);
    const QColor rec = token("rec");
    p.setPen(QPen(rec, 2));
    p.drawLine(QPointF(x, 0), QPointF(x, height() - kBottomPad));
    p.setPen(Qt::NoPen);
    p.setBrush(rec);
    const QPointF head[] = {{x - 5, -2}, {x + 5, -2}, {x, 5}};
    p.drawPolygon(head, 3);
  }
}

void PlaybackTimeline::mousePressEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) return QWidget::mousePressEvent(e);
  const QPoint pos = e->position().toPoint();
  const QRect area = laneArea();
  if (pos.x() < area.left() || pos.x() > area.right() + 1) return;
  press_ = pos;
  moved_ = false;
  const bool onHead = playheadVisible() && std::abs(pos.x() - xForTime(playhead_)) <= kPlayheadGrab;
  if (pos.y() < kRulerHeight || onHead) drag_ = Drag::Playhead;
  else if (flagAt(pos, &pressed_flag_) >= 0) drag_ = Drag::Flag;
  else drag_ = Drag::Select;
  frozen_ = window();
  dragging_ = true;
  if (drag_ == Drag::Playhead) {
    playhead_ = clampToWindow(timeAtX(pos.x()));
    update();
  }
}

void PlaybackTimeline::mouseMoveEvent(QMouseEvent* e) {
  const QPoint pos = e->position().toPoint();
  if (drag_ == Drag::None) return;
  if (std::abs(pos.x() - press_.x()) >= kDragThreshold) moved_ = true;
  if (drag_ == Drag::Flag && moved_) drag_ = Drag::Select;
  if (drag_ == Drag::Playhead) {
    playhead_ = clampToWindow(timeAtX(pos.x()));
  } else if (drag_ == Drag::Select && moved_) {
    const qint64 a = clampToWindow(timeAtX(press_.x())), b = clampToWindow(timeAtX(pos.x()));
    selection_ = {std::min(a, b), std::max(a, b)};
  }
  update();
}

void PlaybackTimeline::mouseReleaseEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton || drag_ == Drag::None) return QWidget::mouseReleaseEvent(e);
  const Drag drag = drag_;
  drag_ = Drag::None;
  const qint64 at = clampToWindow(timeAtX(e->position().x()));
  dragging_ = false;
  switch (drag) {
    case Drag::Playhead: {
      const qint64 target = playhead_;
      update();
      emit seekRequested(target);
      break;
    }
    case Drag::Flag: emit flagActivated(pressed_flag_.flags.first()); break;
    case Drag::Select:
      if (moved_ && selection_.span() > 0) {
        update();
        emit rangeSelected(selection_.from_us, selection_.to_us);
      } else {
        selection_ = {};
        playhead_ = at;
        update();
        emit seekRequested(at);
      }
      break;
    case Drag::None: break;
  }
  if (pending_playhead_ >= 0) {
    playhead_ = pending_playhead_;
    pending_playhead_ = -1;
    update();
  }
}

void PlaybackTimeline::wheelEvent(QWheelEvent* e) {
  const int dy = e->angleDelta().y();
  if (dy == 0) return QWidget::wheelEvent(e);
  const Scale next = zoomed(scale_, dy > 0);
  if (next != scale_) {
    setScale(next);
    emit scaleChanged(next);
  }
  e->accept();
}

bool PlaybackTimeline::event(QEvent* e) {
  if (e->type() != QEvent::ToolTip) return QWidget::event(e);
  auto* he = static_cast<QHelpEvent*>(e);
  const QPoint pos = he->pos();
  const auto hm = [this](qint64 t) { return ui::kit::formatTime(t, ui::kit::TimeFormat::Time, zone_).left(5); };
  QStringList lines;
  FlagCluster c;
  if (flagAt(pos, &c) >= 0) {
    constexpr int kMaxLines = 5;
    for (int i = 0; i < std::min<int>(c.flags.size(), kMaxLines); ++i) {
      const Flag& f = c.flags[i];
      lines << QStringLiteral("%1 %2 %3").arg(timeline::severitySymbol(f.severity),
                                              ui::kit::formatTime(f.at_us, ui::kit::TimeFormat::Time, zone_), f.type);
    }
    if (c.flags.size() > kMaxLines) lines << QStringLiteral("외 %1건").arg(c.flags.size() - kMaxLines);
  } else if (pos.y() < kRulerHeight) {
    const qint64 t = timeAtX(pos.x());
    for (const auto& b : bookmarks_)
      if (std::abs(xForTime(b.s) - pos.x()) <= kFlagGrab || (t >= b.s && t <= b.e))
        lines << QStringLiteral("북마크 %1 %2").arg(b.name, hm(b.s));
  } else if (const int lane = laneAt(pos.y()); lane >= 0 && !loading_) {
    const qint64 t = timeAtX(pos.x());
    // 캔버스 tip: "장애 공백 08:40–09:08 · 연결 끊김 · 네트워크"
    for (const Span& s : lanes_[lane].spans)
      if (t >= s.s && t < s.e)
        lines << QStringLiteral("%1 %2–%3%4").arg(spanKindName(s.kind), hm(s.s), hm(s.e),
                                                  s.why.isEmpty() ? QString() : QStringLiteral(" · ") + s.why);
    if (lines.isEmpty() && pos.x() >= kLabelWidth) lines << QStringLiteral("없음 — 녹화 데이터가 없습니다");
  }
  if (lines.isEmpty()) {
    QToolTip::hideText();
    e->ignore();
  } else {
    QToolTip::showText(he->globalPos(), lines.join(QLatin1Char('\n')), this);
  }
  return true;
}

}  // namespace nvr::client::screens::playback
