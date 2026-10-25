#include "screens/region_group/drop_tree.h"

#include <algorithm>

#include <QDragMoveEvent>
#include <QDropEvent>
#include <QHeaderView>
#include <QMimeData>
#include <QPainter>
#include <QTreeWidgetItemIterator>

#include "ui/theme.h"

namespace nvr::client::screens::region_group {

DropTree::DropTree(QWidget* parent) : QTreeWidget(parent) {
  setHeaderHidden(true);
  setColumnCount(2);
  header()->setStretchLastSection(false);
  header()->setSectionResizeMode(0, QHeaderView::Stretch);
  header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  setDragEnabled(true);
  setAcceptDrops(true);
  setDragDropMode(QAbstractItemView::DragDrop);
  // 복사로 끝내야 QAbstractItemView 가 끈 항목을 지우지 않는다(옮기기는 서버 반영 뒤 다시 그려서)
  setDefaultDropAction(Qt::CopyAction);
  setDropIndicatorShown(false);
  setSelectionMode(QAbstractItemView::SingleSelection);
  setEditTriggers(QAbstractItemView::EditKeyPressed | QAbstractItemView::SelectedClicked);
}

const char* DropTree::mimeType() { return "application/x-nvr-region-group"; }

QTreeWidgetItem* DropTree::makeItem(QChar kind, const QString& id, const QString& text) {
  auto* it = new QTreeWidgetItem(QStringList{text});
  it->setData(0, kKindRole, kind);
  it->setData(0, kIdRole, id);
  it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled);
  return it;
}

QTreeWidgetItem* DropTree::findItem(QChar kind, const QString& id) const {
  for (QTreeWidgetItemIterator it(const_cast<DropTree*>(this)); *it; ++it)
    if ((*it)->data(0, kKindRole).toChar() == kind && (*it)->data(0, kIdRole).toString() == id) return *it;
  return nullptr;
}

DropTree::Where DropTree::whereAt(const QPoint& pos, QTreeWidgetItem** item) const {
  QTreeWidgetItem* it = itemAt(pos);
  *item = it;
  if (!it) return Where::On;
  const QRect r = visualItemRect(it);
  const int edge = std::max(2, r.height() / 4);
  if (pos.y() < r.top() + edge) return Where::Before;
  if (pos.y() > r.bottom() - edge) return Where::After;
  return Where::On;
}

QStringList DropTree::mimeTypes() const { return {QString::fromLatin1(mimeType())}; }

QMimeData* DropTree::mimeData(const QList<QTreeWidgetItem*>& items) const {
  if (items.isEmpty()) return nullptr;
  auto* mime = new QMimeData;
  const QTreeWidgetItem* it = items.first();
  mime->setData(QString::fromLatin1(mimeType()),
                (QString(it->data(0, kKindRole).toChar()) + QLatin1Char(':') + it->data(0, kIdRole).toString()).toUtf8());
  mime->setText(it->text(0));
  return mime;
}

Qt::DropActions DropTree::supportedDropActions() const { return Qt::CopyAction | Qt::MoveAction; }

bool DropTree::decode(const QMimeData* mime, Drag* out) const {
  if (!mime || !mime->hasFormat(QString::fromLatin1(mimeType()))) return false;
  const QString s = QString::fromUtf8(mime->data(QString::fromLatin1(mimeType())));
  if (s.size() < 3 || s[1] != QLatin1Char(':')) return false;
  *out = {s[0], s.mid(2)};
  return true;
}

void DropTree::dragEnterEvent(QDragEnterEvent* event) {
  Drag d;
  if (decode(event->mimeData(), &d)) {
    event->setDropAction(Qt::CopyAction);
    event->accept();
  } else {
    event->ignore();
  }
}

void DropTree::dragMoveEvent(QDragMoveEvent* event) {
  Drag d;
  QTreeWidgetItem* target = nullptr;
  const Where where = whereAt(event->position().toPoint(), &target);
  const bool ok = decode(event->mimeData(), &d) && handler_ && handler_(d, target, where, false);
  hint_ = ok;
  hint_item_ = target;
  hint_where_ = where;
  viewport()->update();
  if (ok) {
    event->setDropAction(Qt::CopyAction);
    event->accept();
  } else {
    event->ignore();
  }
}

void DropTree::dragLeaveEvent(QDragLeaveEvent* event) {
  clearHint();
  QTreeWidget::dragLeaveEvent(event);
}

bool DropTree::dropAt(const Drag& d, const QPoint& pos) {
  QTreeWidgetItem* target = nullptr;
  const Where where = whereAt(pos, &target);
  if (!handler_ || !handler_(d, target, where, false)) return false;
  handler_(d, target, where, true);
  return true;
}

void DropTree::dropEvent(QDropEvent* event) {
  clearHint();
  Drag d;
  if (!decode(event->mimeData(), &d)) return event->ignore();
  // 실행 전에 받아 둔다 — 처리기가 확인 창을 열어도 끌기가 끝나게
  event->setDropAction(Qt::CopyAction);
  event->accept();
  if (!dropAt(d, event->position().toPoint())) event->ignore();
}

void DropTree::clearHint() {
  hint_ = false;
  hint_item_ = nullptr;
  viewport()->update();
}

void DropTree::paintEvent(QPaintEvent* event) {
  QTreeWidget::paintEvent(event);
  if (!hint_) return;
  QPainter p(viewport());
  p.setPen(QPen(ui::ThemeManager::instance().color(QStringLiteral("ac")), 1, Qt::DashLine));
  if (!hint_item_) {
    p.drawRect(viewport()->rect().adjusted(1, 1, -2, -2));
    return;
  }
  const QRect r = visualItemRect(hint_item_).adjusted(0, 0, -1, -1);
  if (hint_where_ == Where::On) {
    p.drawRect(r.adjusted(1, 1, -1, -1));
  } else {
    p.setPen(QPen(ui::ThemeManager::instance().color(QStringLiteral("ac")), 2));
    const int y = hint_where_ == Where::Before ? r.top() : r.bottom();
    p.drawLine(r.left(), y, r.right(), y);
  }
}

}  // namespace nvr::client::screens::region_group
