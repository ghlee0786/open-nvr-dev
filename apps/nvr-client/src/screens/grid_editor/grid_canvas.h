#pragma once
// 편집 그리드 — 칸마다 자식 위젯(objectName "S2-03-<행>-<열>", 속성 selected · camera · span)을 cellRects 자리에 둔다.
// 칸을 누르면 그 칸의 자리를 선택에 넣거나 뺀다. 눌러서 다른 칸까지 끌면 두 칸을 감싸는 사각형의 자리를 고른다.
// 선택은 자리(QPoint x = 열, y = 행) 집합이다 — 병합 칸은 자리 하나만 걸려도 고른 것으로 본다.
#include <functional>
#include <set>
#include <vector>

#include <QPoint>
#include <QRect>
#include <QString>
#include <QWidget>

#include "layout/layout.h"

namespace nvr::client::screens::grid_editor {

class GridCell;

class GridCanvas : public QWidget {
  Q_OBJECT
 public:
  static constexpr int kGap = 4;

  explicit GridCanvas(QWidget* parent = nullptr);

  // 칸을 다시 만든다. 선택은 비운다.
  void setGrid(const layout::Grid& grid);
  const layout::Grid& grid() const { return grid_; }
  void setCameraNames(std::function<QString(const QString&)> names);
  // 카메라 이름을 받는 중(화면 상태 '불러오는 중') — 카메라가 있는 칸은 이름 자리에 회색 막대를 그린다
  void setNamesPending(bool pending);
  bool namesPending() const { return names_pending_; }

  std::vector<QPoint> selection() const;
  // 선택 자리를 감싸는 사각형(비었으면 빈 사각형)
  QRect selectionBounds() const;
  int selectedCount() const { return static_cast<int>(selected_.size()); }
  void clearSelection();
  // 자리 하나를 고르거나 푼다(병합 칸이면 그 칸의 자리 전부)
  void toggle(int r, int c);
  void selectArea(const QRect& area);
  GridCell* cellWidget(int r, int c) const;

 signals:
  void selectionChanged();

 protected:
  void resizeEvent(QResizeEvent* event) override;
  void paintEvent(QPaintEvent* event) override;

 private:
  friend class GridCell;
  // 칸 위젯의 마우스 — 위치는 전역 좌표
  void cellPressed(GridCell* cell, const QPoint& global);
  void cellMoved(const QPoint& global);
  void cellReleased(const QPoint& global);
  QPoint spotAt(const QPoint& global) const;
  void place();
  void refreshCells();

  layout::Grid grid_;
  std::vector<GridCell*> cells_;
  std::set<std::pair<int, int>> selected_;  // (행, 열)
  std::function<QString(const QString&)> names_;
  bool names_pending_ = false;
  bool pressing_ = false, dragged_ = false;
  QPoint anchor_, current_;
  std::set<std::pair<int, int>> before_drag_;
};

// 칸 하나 — 모양만 그리고 마우스는 GridCanvas 로 넘긴다.
class GridCell : public QWidget {
  Q_OBJECT
 public:
  GridCell(GridCanvas* canvas, const layout::Cell& cell);

  const layout::Cell& cell() const { return cell_; }
  bool selected() const { return property("selected").toBool(); }
  void setSelected(bool on);
  void setCameraName(const QString& name);
  // 이름을 받는 중 — 이름 자리에 회색 막대, 접근 이름 "이름 불러오는 중"
  void setPending(bool pending);
  bool pending() const { return pending_; }

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;

 private:
  GridCanvas* canvas_;
  layout::Cell cell_;
  QString name_;
  bool pending_ = false;
};

}  // namespace nvr::client::screens::grid_editor
