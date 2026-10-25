#include "screens/playback/flow_row.h"

#include <algorithm>

#include <QSpacerItem>
#include <QWidget>

namespace nvr::client::screens::playback {

FlowRow::FlowRow(QWidget* parent, int hspacing, int vspacing) : QLayout(parent), h_(hspacing), v_(vspacing) {}

FlowRow::~FlowRow() {
  while (QLayoutItem* it = takeAt(0)) delete it;
}

void FlowRow::addItem(QLayoutItem* item) {
  items_.push_back(item);
  stretch_.push_back(false);
}

void FlowRow::addStretch() {
  items_.push_back(new QSpacerItem(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum));
  stretch_.push_back(true);
  invalidate();
}

QLayoutItem* FlowRow::takeAt(int index) {
  if (index < 0 || index >= items_.size()) return nullptr;
  stretch_.removeAt(index);
  return items_.takeAt(index);
}

QSize FlowRow::minimumSize() const {
  QSize s;
  for (QLayoutItem* it : items_) s = s.expandedTo(it->minimumSize());
  const QMargins mg = contentsMargins();
  return s + QSize(mg.left() + mg.right(), mg.top() + mg.bottom());
}

QSize FlowRow::sizeHint() const {
  // 한 줄에 모두 놓은 폭(줄바꿈 전)
  int w = 0, h = 0, n = 0;
  for (int i = 0; i < items_.size(); ++i) {
    if (stretch_[i] || items_[i]->isEmpty()) continue;
    const QSize s = items_[i]->sizeHint();
    w += s.width() + (n++ ? h_ : 0);
    h = std::max(h, s.height());
  }
  const QMargins mg = contentsMargins();
  return QSize(w + mg.left() + mg.right(), h + mg.top() + mg.bottom());
}

void FlowRow::setGeometry(const QRect& rect) {
  QLayout::setGeometry(rect);
  arrange(rect, false);
}

int FlowRow::arrange(const QRect& rect, bool test_only) const {
  const QMargins mg = contentsMargins();
  const QRect r = rect.adjusted(mg.left(), mg.top(), -mg.right(), -mg.bottom());
  // 줄 나누기 — 늘이개는 폭 0, 앞에 간격도 두지 않는다(빈 div 에도 gap 이 붙지만 남는 폭으로 흡수된다)
  struct Line {
    QList<int> idx;
    int used = 0, height = 0;
  };
  QList<Line> lines(1);
  for (int i = 0; i < items_.size(); ++i) {
    if (items_[i]->isEmpty() && !stretch_[i]) continue;
    Line& cur = lines.back();
    const int w = stretch_[i] ? 0 : items_[i]->sizeHint().width();
    const int add = (cur.idx.isEmpty() || stretch_[i] ? 0 : h_) + w;
    if (!cur.idx.isEmpty() && !stretch_[i] && cur.used + add > r.width()) {
      lines.push_back({});
      lines.back().idx << i;
      lines.back().used = w;
      lines.back().height = items_[i]->sizeHint().height();
      continue;
    }
    cur.idx << i;
    cur.used += add;
    if (!stretch_[i]) cur.height = std::max(cur.height, items_[i]->sizeHint().height());
  }
  int y = r.top();
  for (const Line& line : lines) {
    if (line.idx.isEmpty()) continue;
    int stretches = 0;
    for (int i : line.idx) stretches += stretch_[i] ? 1 : 0;
    const int extra = std::max(0, r.width() - line.used);
    int x = r.left();
    bool first = true;
    for (int i : line.idx) {
      if (stretch_[i]) {
        x += stretches ? extra / stretches : 0;
        continue;
      }
      if (!first) x += h_;
      first = false;
      const QSize s = items_[i]->sizeHint();
      if (!test_only) items_[i]->setGeometry(QRect(QPoint(x, y + (line.height - s.height()) / 2), s));
      x += s.width();
    }
    y += line.height + v_;
  }
  return y - v_ - r.top() + mg.top() + mg.bottom();
}

}  // namespace nvr::client::screens::playback
