#pragma once
// 영상 위 마스크 편집 — 영상 사각형과 같은 크기로 겹쳐 두고, 좌표는 0~1 로 다룬다(해상도와 무관).
//   선택: 누른 마스크를 고른다 · 사각형: 끌어 그린다(끌지 않고 누르면 그 자리에 기본 크기)
//   · 다각형: 점을 차례로 찍고 첫 점을 다시 누르거나 두 번 눌러 닫는다(Esc = 그리던 것 버림). Del = 고른 마스크 지우기.
// 마스크 테두리는 pu, 안은 영상 위 반투명 덮개(vov) — 영상 위라 테마와 무관한 색을 쓴다(pu 만 테마 토큰).
#include <vector>

#include <QWidget>

#include "screens/camera_settings/camera_settings_logic.h"

namespace nvr::client::screens::camera_settings {

class MaskCanvas : public QWidget {
  Q_OBJECT
 public:
  enum class Tool { Select, Rect, Polygon };
  static constexpr double kDefaultRect = 0.2;  // 끌지 않고 누를 때 사각형 한 변(영상 대비)

  explicit MaskCanvas(QWidget* parent = nullptr);

  void setMasks(std::vector<Mask> masks);
  const std::vector<Mask>& masks() const { return masks_; }
  void setTool(Tool tool);
  Tool tool() const { return tool_; }
  void setReadOnly(bool ro);
  QString selected() const { return selected_; }
  void select(const QString& id);
  // 고른 마스크를 지운다(없으면 false)
  bool removeSelected();
  // 그리던 다각형의 점 수(시험용)
  int pendingPoints() const { return static_cast<int>(pending_.size()); }

 signals:
  void masksChanged();
  void selectionChanged(const QString& id);

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void keyPressEvent(QKeyEvent* e) override;

 private:
  QPointF norm(QPointF px) const;
  QPointF px(QPointF n) const;
  QPolygonF polygonPx(const Mask& m) const;
  void add(Mask m);
  void closePolygon();

  std::vector<Mask> masks_;
  Tool tool_ = Tool::Select;
  bool read_only_ = false;
  QString selected_;
  // 그리는 중
  bool dragging_ = false;
  QPointF drag_from_, drag_to_;      // 사각형(정규화)
  std::vector<QPointF> pending_;     // 다각형 점(정규화)
  QPointF hover_;
  int next_id_ = 1;
};

}  // namespace nvr::client::screens::camera_settings
