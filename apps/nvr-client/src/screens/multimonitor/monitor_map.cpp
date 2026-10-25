#include "screens/multimonitor/monitor_map.h"

#include <algorithm>
#include <cmath>

#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include "screens/multimonitor/status_glyph.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::multimonitor {

namespace m = ui::metrics;

namespace {

constexpr int kPad = 16;          // 배치도 위아래 가장자리
constexpr double kPadXRatio = 0.05;  // 왼쪽 가장자리 = 너비의 5%(캔버스 left: 5%) — 배치는 왼쪽에 붙인다
constexpr int kGap = 8;           // 붙은 모니터 사이를 띄운다(상자마다 사방 8 → 사이 16)
constexpr double kGhostScale = 0.75;  // 연결 안 된(기억만 하는) 모니터는 연결된 모니터 쪽 모서리를 두고 3/4 크기로
constexpr int kBoxPadX = 10, kBoxPadY = 8;
constexpr int kHeadH = 20, kResH = 16, kStateH = 16;
constexpr int kChipGap = 4;
constexpr int kNumberPx = 64;     // 식별 번호
// 위치를 모르는 기억 화면의 자리 크기(가상 좌표)
constexpr int kUnknownW = 1920, kUnknownH = 1080;

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

QFont monoFont(int px) {
  QFont f = ui::uiFont(px);
  f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
  return f;
}

// 빗금(연결 안 된 모니터의 화면 영역)
void paintHatch(QPainter& p, const QRectF& r, qreal radius) {
  p.save();
  QPainterPath clip;
  clip.addRoundedRect(r, radius, radius);
  p.setClipPath(clip);
  p.fillRect(r, token("hatch1"));
  p.setPen(QPen(token("hatch2"), 6));
  for (qreal x = r.left() - r.height(); x < r.right(); x += 12)
    p.drawLine(QPointF(x, r.bottom()), QPointF(x + r.height(), r.top()));
  p.restore();
}

}  // namespace

// ── 배치도 ─────────────────────────────────────────────────

MonitorMap::MonitorMap(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("S3-01"));
  setMinimumHeight(260);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] {
    update();
    for (MonitorBox* b : widgets_) b->update();
  });
}

void MonitorMap::setBoxes(const std::vector<BoxInfo>& boxes) {
  // 놓기 처리 중에 불릴 수 있어 앞 상자는 나중에 지운다 — 그동안 objectName 으로 찾히지 않게 떼어 둔다
  for (MonitorBox* b : widgets_) {
    b->hide();
    b->setParent(nullptr);
    b->deleteLater();
  }
  widgets_.clear();
  dragging_ = nullptr;
  boxes_ = boxes;
  if (std::none_of(boxes_.begin(), boxes_.end(), [&](const BoxInfo& b) { return b.item.number == selected_; }))
    selected_ = boxes_.empty() ? 0 : boxes_.front().item.number;
  for (const BoxInfo& b : boxes_) {
    auto* w = new MonitorBox(this, b);
    widgets_.push_back(w);
    w->show();
  }
  setProperty("monitorCount", static_cast<int>(boxes_.size()));
  relayout();
  update();
}

void MonitorMap::setSelected(int number) {
  selected_ = number;
  for (MonitorBox* b : widgets_) {
    b->setProperty("selected", b->info().item.number == number);
    b->update();
  }
}

void MonitorMap::setIdentify(bool on) {
  identify_ = on;
  for (MonitorBox* b : widgets_) b->layoutChips();
}

MonitorBox* MonitorMap::box(int number) const {
  for (MonitorBox* b : widgets_)
    if (b->info().item.number == number) return b;
  return nullptr;
}

void MonitorMap::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(token("ln"));
  p.setBrush(token("rs"));
  p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), m::kRadiusLg, m::kRadiusLg);
  if (boxes_.empty()) {
    // 오류 상태인데 직전 값도 없다 — 원인 + 다음 행동은 화면 위 오류 줄(S3-01-error · [다시 시도])
    p.setFont(ui::uiFont(m::kTextBody));
    p.setPen(token("tx3"));
    p.drawText(rect(), Qt::AlignCenter, QStringLiteral("모니터 정보 없음"));
  }
}

void MonitorMap::resizeEvent(QResizeEvent*) { relayout(); }

void MonitorMap::relayout() {
  if (widgets_.empty()) return;
  // 위치를 모르는 기억 화면은 아는 화면들 오른쪽에 차례로 둔다
  std::vector<QRect> rects;
  QRect known;
  for (const BoxInfo& b : boxes_)
    if (!b.item.ref.geometry.isNull()) known = known.united(b.item.ref.geometry);
  int next_x = known.isNull() ? 0 : known.right() + 1;
  for (const BoxInfo& b : boxes_) {
    if (!b.item.ref.geometry.isNull()) {
      rects.push_back(b.item.ref.geometry);
    } else {
      rects.emplace_back(next_x, known.isNull() ? 0 : known.top(), kUnknownW, kUnknownH);
      next_x += kUnknownW;
    }
  }
  // 연결 안 된 모니터는 작게(점선 · 빗금 상자) — 연결된 모니터들에 가장 가까운 모서리는 그 자리에 둔다
  QRect live;
  for (size_t i = 0; i < boxes_.size(); ++i)
    if (boxes_[i].item.connected()) live = live.united(rects[i]);
  if (!live.isNull()) {
    const QPointF c = QRectF(live).center();
    for (size_t i = 0; i < boxes_.size(); ++i) {
      if (boxes_[i].item.connected()) continue;
      const QRect r = rects[i];
      const int w = qRound(r.width() * kGhostScale), h = qRound(r.height() * kGhostScale);
      const bool right = std::abs(r.right() + 1 - c.x()) < std::abs(r.left() - c.x());
      const bool bottom = std::abs(r.bottom() + 1 - c.y()) < std::abs(r.top() - c.y());
      rects[i] = QRect(right ? r.right() + 1 - w : r.left(), bottom ? r.bottom() + 1 - h : r.top(), w, h);
    }
  }
  QRect all;
  for (const QRect& r : rects) all = all.united(r);
  const double pad_x = std::max<double>(kPad, width() * kPadXRatio);
  const double sx = (width() - 2.0 * pad_x) / std::max(1, all.width());
  const double sy = (height() - 2.0 * kPad) / std::max(1, all.height());
  const double s = std::max(0.0, std::min(sx, sy));
  const double ox = pad_x, oy = (height() - all.height() * s) / 2.0;
  for (size_t i = 0; i < widgets_.size(); ++i) {
    const QRect& r = rects[i];
    const QRectF f(ox + (r.x() - all.x()) * s, oy + (r.y() - all.y()) * s, r.width() * s, r.height() * s);
    widgets_[i]->setGeometry(f.toRect().adjusted(kGap, kGap, -kGap, -kGap));
  }
  setSelected(selected_);
}

void MonitorMap::startDrag(WindowChip* chip) { dragging_ = chip; }

MonitorBox* MonitorMap::boxAt(const QPoint& global) const {
  for (MonitorBox* b : widgets_)
    if (b->isVisible() && b->rect().contains(b->mapFromGlobal(global))) return b;
  return nullptr;
}

void MonitorMap::finishDrag(const QPoint& global, MonitorBox* target) {
  for (MonitorBox* b : widgets_) b->setDropHighlight(false);
  QPointer<WindowChip> chip = dragging_;
  dragging_ = nullptr;
  if (!chip) return;
  if (!target) target = boxAt(global);
  if (!target) return;
  const int number = target->info().item.number;
  if (target == chip->parentWidget()) {
    emit monitorPicked(number);  // 움직이지 않은 누르기 = 그 모니터 고르기
    return;
  }
  if (target->info().item.connected()) emit windowDropped(chip->info().tab, number);
}

// ── 모니터 상자 ─────────────────────────────────────────────

MonitorBox::MonitorBox(MonitorMap* map, const BoxInfo& info) : QWidget(map), map_(map), info_(info) {
  const MonitorItem& it = info_.item;
  setObjectName(QStringLiteral("S3-01-%1").arg(it.number));
  setProperty("connected", it.connected());
  setProperty("primary", it.primary);
  setProperty("windows", static_cast<int>(info_.chips.size()));
  setProperty("alarm", info_.alarm);
  // 그리는 글자(머리 오른쪽 태그 · 아래 상태 줄) — 시험 · E2E 가 본다
  setProperty("tag", info_.alarm ? QStringLiteral("⚑ 알람") : it.primary ? QStringLiteral("주") : QString());
  const int n = static_cast<int>(info_.chips.size());
  setProperty("state", it.connected() ? (n ? QStringLiteral("● 연결 · 창 %1").arg(n) : QStringLiteral("● 연결"))
                                      : QStringLiteral("○ 연결 안 됨"));
  setFocusPolicy(Qt::StrongFocus);
  setAccessibleName(QStringLiteral("모니터 %1 %2%3%4%5")
                        .arg(it.number)
                        .arg(info_.name, it.connected() ? QString() : QStringLiteral(" 연결 안 됨"),
                             it.primary ? QStringLiteral(" 주 모니터") : QString(),
                             info_.alarm ? QStringLiteral(" 알람 모니터") : QString()));
  for (const ChipInfo& c : info_.chips) chips_.push_back(new WindowChip(map, c, this));
  number_ = new QLabel(QString::number(it.number), this);
  number_->setObjectName(QStringLiteral("S3-01-%1-no").arg(it.number));
  number_->setAlignment(Qt::AlignCenter);
  number_->setAttribute(Qt::WA_TransparentForMouseEvents);
  ui::kit::setThemedStyle(number_, QStringLiteral("QLabel { color: {{ac}}; background: transparent; }"));
  number_->hide();
}

QRect MonitorBox::screenArea() const {
  const int top = kBoxPadY + kHeadH + kChipGap + kResH + kChipGap;
  const int bottom = height() - kBoxPadY - kStateH - kChipGap;
  return QRect(kBoxPadX, top, width() - 2 * kBoxPadX, std::max(0, bottom - top));
}

void MonitorBox::setDropHighlight(bool on) {
  if (drop_ == on) return;
  drop_ = on;
  update();
}

void MonitorBox::resizeEvent(QResizeEvent*) { layoutChips(); }

void MonitorBox::layoutChips() {
  const QRect area = screenArea().adjusted(4, 4, -4, -4);
  const int n = static_cast<int>(chips_.size());
  if (n > 0) {
    const int h = std::max(0, (area.height() - kChipGap * (n - 1)) / n);
    for (int i = 0; i < n; ++i) chips_[i]->setGeometry(area.left(), area.top() + i * (h + kChipGap), area.width(), h);
  }
  const bool show = map_->identify() && info_.item.connected();
  number_->setVisible(show);
  if (show) {
    number_->setFont(ui::uiFont(std::clamp(screenArea().height() * 4 / 5, m::kTextMd, kNumberPx), QFont::DemiBold));
    number_->setGeometry(screenArea());
    number_->raise();
  }
}

void MonitorBox::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const MonitorItem& it = info_.item;
  const bool sel = map_->selected() == it.number, on = it.connected();
  QPen pen(token(drop_ || sel ? "ac" : on ? "ln3" : "ev"), on && !sel && !drop_ ? 1 : 2, on || drop_ ? Qt::SolidLine : Qt::DashLine);
  p.setPen(pen);
  p.setBrush(token("pn"));
  const qreal inset = pen.widthF() / 2;
  p.drawRoundedRect(QRectF(rect()).adjusted(inset, inset, -inset, -inset), m::kRadiusMd, m::kRadiusMd);
  if (hasFocus()) {
    p.setPen(QPen(token("ac"), m::kFocusRing));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(rect()).adjusted(4, 4, -4, -4), m::kRadiusSm, m::kRadiusSm);
  }

  const int w = width() - 2 * kBoxPadX;
  QRect head(kBoxPadX, kBoxPadY, w, kHeadH);
  p.setFont(ui::uiFont(m::kTextMd - 1, QFont::DemiBold));
  p.setPen(token("tx"));
  const QString no = QString::number(it.number);
  p.drawText(head, Qt::AlignLeft | Qt::AlignVCenter, no);
  const int no_w = p.fontMetrics().horizontalAdvance(no) + m::kSpaceMd;
  int tag_w = 0;
  // 알람 모니터 표시가 주 모니터 표시보다 앞선다(캔버스 tag)
  if (const QString tag = property("tag").toString(); !tag.isEmpty()) {
    p.setFont(ui::uiFont(m::kTextXs, QFont::DemiBold));
    drawGlyphText(p, head, Qt::AlignRight | Qt::AlignVCenter, tag, token(info_.alarm ? "evt" : "tx3"));
    tag_w = glyphTextWidth(p.fontMetrics(), tag) + m::kSpaceMd;
  }
  p.setFont(ui::uiFont(m::kTextBody));
  p.setPen(token("tx"));
  const QRect name = head.adjusted(no_w, 0, -tag_w, 0);
  p.drawText(name, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(info_.name, Qt::ElideRight, name.width()));

  p.setFont(monoFont(m::kTextXs));
  p.setPen(token("tx3"));
  const QRect res(kBoxPadX, head.bottom() + 1 + kChipGap, w, kResH);
  p.drawText(res, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(resolutionText(it), Qt::ElideRight, w));

  const QRect area = screenArea();
  if (on) {
    p.setPen(Qt::NoPen);
    p.setBrush(token("bg"));
    p.drawRoundedRect(area, m::kRadiusXs, m::kRadiusXs);
  } else {
    paintHatch(p, area, m::kRadiusXs);
  }

  p.setFont(ui::uiFont(m::kTextXs));
  drawGlyphText(p, QRect(kBoxPadX, height() - kBoxPadY - kStateH, w, kStateH), Qt::AlignLeft | Qt::AlignVCenter,
                property("state").toString(),
                token(on ? "okt" : "evt"));
}

void MonitorBox::mousePressEvent(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
  setFocus(Qt::MouseFocusReason);
  emit map_->monitorPicked(info_.item.number);
}

void MonitorBox::mouseReleaseEvent(QMouseEvent* event) {
  // 합성 끌기는 놓는 이벤트를 놓을 자리에 보낸다
  if (event->button() == Qt::LeftButton && map_->dragging_) return map_->finishDrag(event->globalPosition().toPoint(), this);
  QWidget::mouseReleaseEvent(event);
}

void MonitorBox::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
    emit map_->monitorPicked(info_.item.number);
    return;
  }
  QWidget::keyPressEvent(event);
}

// ── 창 상자 ─────────────────────────────────────────────────

WindowChip::WindowChip(MonitorMap* map, const ChipInfo& info, QWidget* parent) : QWidget(parent), map_(map), info_(info) {
  setObjectName(info_.window_id.isEmpty() ? QStringLiteral("S3-01-win-main") : QStringLiteral("S3-01-win-") + info_.window_id);
  setProperty("tab", info_.tab);
  setProperty("moved", info_.moved);
  setAccessibleName(info_.label);
  setToolTip(info_.window_id.isEmpty() ? info_.label : info_.label + QStringLiteral(" — 다른 모니터로 끌어 옮긴다"));
  if (!info_.window_id.isEmpty()) setCursor(Qt::OpenHandCursor);
}

void WindowChip::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const bool main = info_.window_id.isEmpty();
  p.setPen(QPen(token(info_.moved ? "ev" : main ? "ac" : "ln3"), 1, info_.moved ? Qt::DashLine : Qt::SolidLine));
  p.setBrush(token("acb"));
  p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), m::kRadiusXs, m::kRadiusXs);
  p.setFont(ui::uiFont(m::kTextXs));
  p.setPen(token("act"));
  const QRect text = rect().adjusted(7, 5, -7, -3);
  p.drawText(text, Qt::AlignLeft | Qt::AlignTop, p.fontMetrics().elidedText(info_.label, Qt::ElideRight, text.width()));
}

void WindowChip::mousePressEvent(QMouseEvent* event) {
  if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
  if (auto* box = qobject_cast<MonitorBox*>(parentWidget())) emit map_->monitorPicked(box->info().item.number);
  if (!info_.window_id.isEmpty()) map_->startDrag(this);
}

void WindowChip::mouseMoveEvent(QMouseEvent* event) {
  if (map_->dragging_ != this) return QWidget::mouseMoveEvent(event);
  setCursor(Qt::ClosedHandCursor);
  MonitorBox* over = map_->boxAt(event->globalPosition().toPoint());
  for (MonitorBox* b : map_->widgets_) b->setDropHighlight(b == over && b != parentWidget() && b->info().item.connected());
}

void WindowChip::mouseReleaseEvent(QMouseEvent* event) {
  if (map_->dragging_ != this) return QWidget::mouseReleaseEvent(event);
  setCursor(Qt::OpenHandCursor);
  map_->finishDrag(event->globalPosition().toPoint(), nullptr);
}

}  // namespace nvr::client::screens::multimonitor
