#include "screens/region_group/drop_tree.h"

#include <algorithm>

#include <QApplication>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QHeaderView>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QTreeWidgetItemIterator>

#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::region_group {

namespace m = ui::metrics;

namespace {

QColor token(const QVariant& v, const char* fallback) {
  const QString t = v.toString();
  return ui::ThemeManager::instance().color(t.isEmpty() ? QString::fromLatin1(fallback) : t);
}

QFont monoFont(int px) {
  QFont f;
  f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas")});
  f.setPixelSize(px);
  return f;
}

// 카드 치수(캔버스 미배치 카드: 바깥 12 · 사이 6 · 안쪽 7 10 · 이름 13 · 아랫줄 11 · 제안 줄 24)
constexpr int kCardOuterX = 12, kCardOuterY = 3, kCardPadX = 10, kCardPadY = 7;
constexpr int kNameLine = 18, kSubLine = 15, kSuggestGap = 6;

QRect cardRect(const QRect& item) { return item.adjusted(kCardOuterX, kCardOuterY, -kCardOuterX, -kCardOuterY); }

QString suggestButtonText() { return QStringLiteral("제안대로"); }

// 제안 칩 · [제안대로] 자리
void suggestRects(const QRect& item, const QString& chip, QRect* chip_rect, QRect* button_rect) {
  const QRect card = cardRect(item);
  const int top = card.top() + kCardPadY + kNameLine + kSubLine + kSuggestGap;
  const QFontMetrics chip_fm(ui::uiFont(m::kTextXs));
  const QFontMetrics btn_fm(ui::uiFont(m::kTextSm));
  const int btn_w = btn_fm.horizontalAdvance(suggestButtonText()) + 2 * m::kSpaceMd;
  // 좁은 열에서는 칩을 줄이고(글자는 말줄임) 버튼은 늘 카드 안에 둔다
  const int room = card.width() - 2 * kCardPadX - btn_w - m::kSpaceSm;
  const int chip_w = std::max(0, std::min(chip_fm.horizontalAdvance(chip) + 18, room));
  *chip_rect = QRect(card.left() + kCardPadX, top + 2, chip_w, m::kBadge);
  *button_rect = QRect(chip_rect->right() + 1 + m::kSpaceSm, top, btn_w, m::kControlSmall);
}

}  // namespace

// ---------------------------------------------------------------- 행 그리기

QRect RowDelegate::suggestButtonRect(const QRect& item_rect, const QModelIndex& index) {
  const QString chip = index.data(kSuggestRole).toString();
  if (!index.data(kCardRole).toBool() || chip.isEmpty()) return {};
  QRect c, b;
  suggestRects(item_rect, chip, &c, &b);
  return b;
}

QSize RowDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const {
  QSize s = QStyledItemDelegate::sizeHint(option, index);
  if (index.data(kCardRole).toBool()) {
    int h = 2 * kCardOuterY + 2 * kCardPadY + kNameLine + kSubLine;
    if (!index.data(kSuggestRole).toString().isEmpty()) h += kSuggestGap + m::kControlSmall;
    return {s.width(), h};
  }
  if (index.column() == 0) {
    const QString badge = index.data(kBadgeRole).toString();
    if (!badge.isEmpty()) s.rwidth() += QFontMetrics(ui::uiFont(m::kTextXs)).horizontalAdvance(badge) + 14;
    const QString meta = index.data(kMetaRole).toString();
    if (!meta.isEmpty()) s.rwidth() += option.fontMetrics.horizontalAdvance(meta) + 6;
  }
  s.setHeight(std::max(s.height(), m::kRow));
  return s;
}

void RowDelegate::paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const {
  auto& theme = ui::ThemeManager::instance();
  QStyleOptionViewItem opt(option);
  initStyleOption(&opt, index);
  const QString text = opt.text;
  p->save();
  p->setRenderHint(QPainter::Antialiasing, true);
  if (index.data(kCardRole).toBool()) {
    // 카드: 고르면 강조 테두리 + 선택 바탕(캔버스의 "끄는 중" 카드)
    const bool sel = opt.state & QStyle::State_Selected;
    const QRectF card = QRectF(cardRect(opt.rect)).adjusted(0.5, 0.5, -0.5, -0.5);
    p->setPen(QPen(theme.color(sel ? QStringLiteral("ac") : QStringLiteral("ln2")), 1));
    p->setBrush(sel ? theme.color(QStringLiteral("sel")) : QColor(Qt::transparent));
    p->drawRoundedRect(card, m::kRadiusMd, m::kRadiusMd);
    const int x = int(card.left()) + kCardPadX, w = int(card.width()) - 2 * kCardPadX;
    int y = int(card.top()) + kCardPadY;
    p->setFont(ui::uiFont(m::kTextBody));
    p->setPen(theme.color(QStringLiteral("tx")));
    p->drawText(QRect(x, y, w, kNameLine), Qt::AlignLeft | Qt::AlignVCenter, p->fontMetrics().elidedText(text, Qt::ElideRight, w));
    y += kNameLine;
    const QString sub = index.data(kSubRole).toString();
    p->setFont(index.data(kSubMonoRole).toBool() ? monoFont(m::kTextXs) : ui::uiFont(m::kTextXs));
    p->setPen(token(index.data(kSubToneRole), "tx3"));
    p->drawText(QRect(x, y, w, kSubLine), Qt::AlignLeft | Qt::AlignVCenter, p->fontMetrics().elidedText(sub, Qt::ElideRight, w));
    const QString chip = index.data(kSuggestRole).toString();
    if (!chip.isEmpty()) {
      QRect c, b;
      suggestRects(opt.rect, chip, &c, &b);
      p->setPen(QPen(theme.color(QStringLiteral("ln2")), 1));
      p->setBrush(Qt::NoBrush);
      p->drawRoundedRect(QRectF(c).adjusted(0.5, 0.5, -0.5, -0.5), c.height() / 2.0, c.height() / 2.0);
      p->setFont(ui::uiFont(m::kTextXs));
      p->setPen(theme.color(QStringLiteral("tx2")));
      p->drawText(c, Qt::AlignCenter, p->fontMetrics().elidedText(chip, Qt::ElideRight, std::max(0, c.width() - 12)));
      // [제안대로] — 보조 버튼 모양(작게 24)
      p->setPen(QPen(theme.color(QStringLiteral("ln2")), 1));
      p->setBrush(theme.color(QStringLiteral("pn")));
      p->drawRoundedRect(QRectF(b).adjusted(0.5, 0.5, -0.5, -0.5), m::kRadiusMd, m::kRadiusMd);
      p->setFont(ui::uiFont(m::kTextSm));
      p->setPen(theme.color(QStringLiteral("tx")));
      p->drawText(b, Qt::AlignCenter, suggestButtonText());
    }
    p->restore();
    return;
  }
  // 행: 바탕 · 선택은 스타일이, 글자는 여기서 [배지] 이름 · 덧붙임
  opt.text.clear();
  const QWidget* w = opt.widget;
  QStyle* style = w ? w->style() : QApplication::style();
  style->drawControl(QStyle::CE_ItemViewItem, &opt, p, w);
  const QVariant fg = index.data(Qt::ForegroundRole);
  if (index.column() != 0) {
    p->setFont(opt.font);
    p->setPen(fg.isValid() ? fg.value<QBrush>().color() : theme.color(QStringLiteral("tx4")));
    p->drawText(opt.rect.adjusted(4, 0, -m::kSpaceLg, 0), Qt::AlignRight | Qt::AlignVCenter, text);
    p->restore();
    return;
  }
  const QRect r = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, w);
  int x = r.left();
  const QString badge = index.data(kBadgeRole).toString();
  if (!badge.isEmpty()) {
    p->setFont(ui::uiFont(m::kTextXs));
    const int bw = p->fontMetrics().horizontalAdvance(badge) + 8, bh = 16;
    const QRectF br(x + 0.5, r.center().y() - bh / 2.0 + 0.5, bw - 1, bh - 1);
    p->setPen(QPen(theme.color(QStringLiteral("ln3")), 1));
    p->setBrush(Qt::NoBrush);
    p->drawRoundedRect(br, m::kRadiusXs, m::kRadiusXs);
    p->setPen(token(index.data(kBadgeToneRole), "tx2"));
    p->drawText(br, Qt::AlignCenter, badge);
    x += bw + m::kSpaceSm;
  }
  p->setFont(opt.font);
  p->setPen(fg.isValid() ? fg.value<QBrush>().color() : theme.color(QStringLiteral("tx")));
  const QString meta = index.data(kMetaRole).toString();
  const int avail = std::max(0, r.right() - x);
  const QString name = opt.fontMetrics.elidedText(text, Qt::ElideRight, avail);
  p->drawText(QRect(x, r.top(), avail, r.height()), Qt::AlignLeft | Qt::AlignVCenter, name);
  x += opt.fontMetrics.horizontalAdvance(name) + m::kSpaceSm;
  if (!meta.isEmpty() && x < r.right()) {
    QFont mf = opt.font;
    mf.setWeight(QFont::Normal);
    p->setFont(mf);
    p->setPen(token(index.data(kMetaToneRole), "tx3"));
    const int left = std::max(0, r.right() - x);
    p->drawText(QRect(x, r.top(), left, r.height()), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(mf).elidedText(meta, Qt::ElideRight, left));
  }
  p->restore();
}

bool RowDelegate::editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option,
                              const QModelIndex& index) {
  if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease ||
      event->type() == QEvent::MouseButtonDblClick) {
    const QRect b = suggestButtonRect(option.rect, index);
    auto* me = static_cast<QMouseEvent*>(event);
    if (b.isValid() && me->button() == Qt::LeftButton && b.contains(me->position().toPoint())) {
      if (event->type() == QEvent::MouseButtonRelease) emit suggestClicked(index);
      return true;  // 버튼 위 누름은 고르기 · 끌기로 쓰지 않는다
    }
  }
  return QStyledItemDelegate::editorEvent(event, model, option, index);
}

// ---------------------------------------------------------------- 트리

DropTree::DropTree(QWidget* parent) : QTreeWidget(parent) {
  auto* delegate = new RowDelegate(this);
  setItemDelegate(delegate);
  connect(delegate, &RowDelegate::suggestClicked, this, [this](const QModelIndex& index) {
    if (QTreeWidgetItem* it = itemFromIndex(index)) emit suggestClicked(it);
  });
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

void DropTree::setCardMode(bool on) {
  setColumnCount(on ? 1 : 2);
  if (!on) {
    header()->setSectionResizeMode(0, QHeaderView::Stretch);
    header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  }
  setRootIsDecorated(!on);
  setIndentation(on ? 0 : 18);
  setProperty("cards", on);
}

void DropTree::drawRow(QPainter* painter, const QStyleOptionViewItem& options, const QModelIndex& index) const {
  QTreeWidget::drawRow(painter, options, index);
  if (selection_bar_ && selectionModel() && selectionModel()->isSelected(index))
    painter->fillRect(QRect(0, options.rect.top(), 2, options.rect.height()), ui::ThemeManager::instance().color(QStringLiteral("ac")));
}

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
