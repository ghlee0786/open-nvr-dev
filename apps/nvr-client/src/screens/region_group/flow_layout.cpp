#include "screens/region_group/flow_layout.h"

#include <algorithm>

#include <QWidget>

namespace nvr::client::screens::region_group {

FlowLayout::FlowLayout(QWidget* parent, int hspace, int vspace) : QLayout(parent), hspace_(hspace), vspace_(vspace) {}

FlowLayout::~FlowLayout() {
  while (QLayoutItem* item = takeAt(0)) delete item;
}

void FlowLayout::addItem(QLayoutItem* item) { items_.append(item); }

QLayoutItem* FlowLayout::takeAt(int index) {
  if (index < 0 || index >= items_.size()) return nullptr;
  if (stretch_at_ > index) --stretch_at_;
  return items_.takeAt(index);
}

int FlowLayout::heightForWidth(int width) const { return doLayout(QRect(0, 0, width, 0), true); }

void FlowLayout::setGeometry(const QRect& rect) {
  QLayout::setGeometry(rect);
  doLayout(rect, false);
}

QSize FlowLayout::sizeHint() const {
  // 한 줄에 모두 놓은 너비 · 가장 높은 항목
  const QMargins mg = contentsMargins();
  int w = 0, h = 0, n = 0;
  for (QLayoutItem* item : items_) {
    if (item->isEmpty()) continue;
    const QSize s = item->sizeHint();
    w += s.width() + (n++ ? hspace_ : 0);
    h = std::max(h, s.height());
  }
  return {w + mg.left() + mg.right(), h + mg.top() + mg.bottom()};
}

QSize FlowLayout::minimumSize() const {
  QSize s;
  for (QLayoutItem* item : items_)
    if (!item->isEmpty()) s = s.expandedTo(item->minimumSize());
  const QMargins mg = contentsMargins();
  return s + QSize(mg.left() + mg.right(), mg.top() + mg.bottom());
}

int FlowLayout::doLayout(const QRect& rect, bool test_only) const {
  const QMargins mg = contentsMargins();
  const QRect area = rect.adjusted(mg.left(), mg.top(), -mg.right(), -mg.bottom());
  struct Placed {
    QLayoutItem* item;
    int index;
    QSize size;
  };
  QList<QList<Placed>> lines(1);
  int x = 0;
  for (int i = 0; i < items_.size(); ++i) {
    QLayoutItem* item = items_[i];
    if (item->isEmpty()) continue;
    QSize s = item->sizeHint().boundedTo(QSize(area.width(), QWIDGETSIZE_MAX)).expandedTo(item->minimumSize());
    if (!lines.last().isEmpty() && x + s.width() > area.width()) {
      lines.emplaceBack();
      x = 0;
    }
    lines.last().append(Placed{item, i, s});
    x += s.width() + hspace_;
  }
  if (lines.first().isEmpty()) return mg.top() + mg.bottom();
  int y = area.top();
  for (const QList<Placed>& line : lines) {
    if (line.isEmpty()) continue;
    int h = 0, end = 0;
    for (const Placed& p : line) {
      h = std::max(h, p.size.height());
      end += p.size.width() + (end ? hspace_ : 0);
    }
    // 빈칸 뒤 항목은 줄의 오른쪽 끝으로
    const int shift = stretch_at_ >= 0 ? std::max(0, area.width() - end) : 0;
    if (!test_only) {
      int px = area.left();
      for (const Placed& p : line) {
        const int dx = p.index >= stretch_at_ && stretch_at_ >= 0 ? shift : 0;
        p.item->setGeometry(QRect(QPoint(px + dx, y + (h - p.size.height()) / 2), p.size));
        px += p.size.width() + hspace_;
      }
    }
    y += h + vspace_;
  }
  return y - vspace_ - rect.top() + mg.bottom();
}

}  // namespace nvr::client::screens::region_group
