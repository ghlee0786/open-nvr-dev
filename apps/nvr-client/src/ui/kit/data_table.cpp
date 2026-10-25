#include "ui/kit/data_table.h"

#include <QHeaderView>
#include <QPainter>
#include <QStyledItemDelegate>

#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui::kit {

namespace {

// 숫자 열 정렬 · tnum, 선택 행 왼쪽 2px ac 막대(QSS 로는 첫 칸에만 그릴 수 없다)
class Delegate : public QStyledItemDelegate {
 public:
  explicit Delegate(DataTable* table) : QStyledItemDelegate(table), table_(table) {}

  void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override {
    QStyledItemDelegate::initStyleOption(option, index);
    if (table_->isNumericColumn(index.column())) {
      option->displayAlignment = Qt::AlignRight | Qt::AlignVCenter;
      setTabularNumbers(option->font);
    }
  }

  void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    QStyledItemDelegate::paint(painter, option, index);
    if (index.column() == 0 && (option.state & QStyle::State_Selected))
      painter->fillRect(QRect(option.rect.left(), option.rect.top(), 2, option.rect.height()),
                        ThemeManager::instance().color(u"ac"));
  }

 private:
  DataTable* table_;
};

}  // namespace

DataTable::DataTable(QWidget* parent) : QTableView(parent) {
  setObjectName(QStringLiteral("dataTable"));
  setItemDelegate(new Delegate(this));
  setShowGrid(false);
  setAlternatingRowColors(false);
  setSelectionBehavior(QAbstractItemView::SelectRows);
  setSelectionMode(QAbstractItemView::SingleSelection);
  setSortingEnabled(true);
  setWordWrap(false);
  setTextElideMode(Qt::ElideRight);
  verticalHeader()->hide();
  verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  verticalHeader()->setDefaultSectionSize(metrics::kRow);
  horizontalHeader()->setFixedHeight(metrics::kRow);
  horizontalHeader()->setHighlightSections(false);
  horizontalHeader()->setStretchLastSection(true);
  horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  setThemedStyle(this, QStringLiteral("#dataTable::item { border-bottom: 1px solid {{ln}}; padding: 0 %2px; }"
                                      " #dataTable QHeaderView::section { font-size: %1px; }")
                           .arg(metrics::kTextSm)
                           .arg(metrics::kSpaceSm));
}

void DataTable::setNumericColumn(int column, bool numeric) {
  if (numeric)
    numeric_.insert(column);
  else
    numeric_.remove(column);
  viewport()->update();
}

}  // namespace nvr::client::ui::kit
