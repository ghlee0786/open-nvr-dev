#pragma once
// 표 — 행 · 머리 28, 줄무늬 없이 ln 행 구분선, 선택 행 sel + 왼쪽 2px ac 막대, 행 단위 선택, 머리 눌러 정렬.
// 모델(QAbstractItemModel)은 화면이 준다 — 행이 많아도 가상화된다. 숫자 열은 setNumericColumn 으로 오른쪽 정렬 + tnum.
// 빈 · 불러오는 중 · 오류 상태는 ScreenState 로 감싼다.
#include <QSet>
#include <QTableView>

namespace nvr::client::ui::kit {

class DataTable : public QTableView {
  Q_OBJECT
 public:
  explicit DataTable(QWidget* parent = nullptr);

  void setNumericColumn(int column, bool numeric = true);
  bool isNumericColumn(int column) const { return numeric_.contains(column); }

 private:
  QSet<int> numeric_;
};

}  // namespace nvr::client::ui::kit
