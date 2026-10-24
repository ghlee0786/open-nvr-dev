#include "screens/camera_settings/schedule_grid.h"

#include <QMouseEvent>
#include <QPainter>

#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::camera_settings {

namespace m = ui::metrics;

namespace {

constexpr int kDayW = 30, kAxisH = 16, kCellH = 20, kGap = 2;
const QString kDayNames[kDays] = {QStringLiteral("월"), QStringLiteral("화"), QStringLiteral("수"), QStringLiteral("목"),
                                  QStringLiteral("금"), QStringLiteral("토"), QStringLiteral("일")};

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

}  // namespace

void paintScheduleCell(QPainter& p, const QRectF& r, char kind) {
  p.save();
  switch (kind) {
    case kEvent: {
      p.setPen(Qt::NoPen);
      p.setBrush(token("wb"));
      p.drawRoundedRect(r, 2, 2);
      QBrush hatch(token("laneev"), Qt::BDiagPattern);
      p.setBrush(hatch);
      p.drawRoundedRect(r, 2, 2);
      p.setPen(QPen(token("laneev"), 1));
      p.setBrush(Qt::NoBrush);
      p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
      break;
    }
    case kNone:
      p.setPen(QPen(token("ln3"), 1, Qt::DashLine));
      p.setBrush(token("bg"));
      p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
      break;
    default:
      p.setPen(Qt::NoPen);
      p.setBrush(token("lane"));
      p.drawRoundedRect(r, 2, 2);
      break;
  }
  p.restore();
}

ScheduleGrid::ScheduleGrid(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("S10-04-grid"));
  setAccessibleName(QStringLiteral("주간 녹화 스케줄"));
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { update(); });
}

void ScheduleGrid::setSchedule(const Schedule& s) {
  schedule_ = s;
  update();
}

void ScheduleGrid::setEditable(bool editable) {
  editable_ = editable;
  setCursor(editable ? Qt::PointingHandCursor : Qt::ArrowCursor);
  update();
}

QSize ScheduleGrid::sizeHint() const { return {720, kAxisH + kDays * (kCellH + kGap)}; }
QSize ScheduleGrid::minimumSizeHint() const { return {kDayW + kHours * 10, kAxisH + kDays * (kCellH + kGap)}; }

QRectF ScheduleGrid::cellRect(int day, int hour) const {
  const double w = (width() - kDayW - kGap * (kHours - 1)) / double(kHours);
  return {kDayW + hour * (w + kGap), double(kAxisH + day * (kCellH + kGap)), w, double(kCellH)};
}

QPoint ScheduleGrid::cellCenter(int day, int hour) const { return cellRect(day, hour).center().toPoint(); }

void ScheduleGrid::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  if (!editable_) p.setOpacity(ui::kDisabledOpacity);
  QFont small = ui::uiFont(m::kTextXs);
  ui::setTabularNumbers(small);
  p.setFont(small);
  p.setPen(token("tx3"));
  for (int h = 0; h < kHours; h += 3) {
    const QRectF r = cellRect(0, h);
    p.drawText(QRectF(r.left(), 0, 30, kAxisH), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("%1").arg(h, 2, 10, QLatin1Char('0')));
  }
  p.setFont(ui::uiFont(m::kTextSm));
  for (int d = 0; d < kDays; ++d) {
    p.setPen(token("tx2"));
    p.drawText(QRectF(0, cellRect(d, 0).top(), kDayW, kCellH), Qt::AlignVCenter | Qt::AlignLeft, kDayNames[d]);
    for (int h = 0; h < kHours; ++h) paintScheduleCell(p, cellRect(d, h), schedule_.at(d, h));
  }
}

void ScheduleGrid::paintAt(QPoint pos) {
  if (!editable_) return;
  for (int d = 0; d < kDays; ++d)
    for (int h = 0; h < kHours; ++h)
      if (cellRect(d, h).adjusted(-kGap / 2.0, -kGap / 2.0, kGap / 2.0, kGap / 2.0).contains(pos)) {
        char& c = schedule_.cells[d * kHours + h];
        if (c == brush_) return;
        c = brush_;
        update();
        emit changed();
        return;
      }
}

void ScheduleGrid::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton) paintAt(e->position().toPoint());
}

void ScheduleGrid::mouseMoveEvent(QMouseEvent* e) {
  if (e->buttons() & Qt::LeftButton) paintAt(e->position().toPoint());
}

}  // namespace nvr::client::screens::camera_settings
