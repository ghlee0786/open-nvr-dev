#pragma once
// 주간 녹화 스케줄 7×24 칸 — 붓(연속 · 이벤트 · 안 함)을 고른 뒤 칸을 누르거나 끌어 칠한다.
// 칸 모양은 색만으로 가르지 않는다: 연속 = 채움 · 이벤트 = 빗금 · 안 함 = 점선 테두리.
#include <QWidget>

#include "screens/camera_settings/camera_settings_logic.h"

class QPainter;

namespace nvr::client::screens::camera_settings {

class ScheduleGrid : public QWidget {
  Q_OBJECT
 public:
  explicit ScheduleGrid(QWidget* parent = nullptr);

  void setSchedule(const Schedule& s);
  const Schedule& schedule() const { return schedule_; }
  void setBrush(char kind) { brush_ = kind; }
  char brush() const { return brush_; }
  // 스케줄 모드가 아니거나 읽기 전용이면 칠할 수 없고 흐리게 보인다
  void setEditable(bool editable);
  bool editable() const { return editable_; }
  // 시험용: 칸 가운데(위젯 좌표)
  QPoint cellCenter(int day, int hour) const;

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

 signals:
  void changed();

 protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;

 private:
  QRectF cellRect(int day, int hour) const;
  void paintAt(QPoint pos);

  Schedule schedule_;
  char brush_ = kContinuous;
  bool editable_ = true;
};

// 범례 · 붓 단추의 작은 견본(칸과 같은 모양)
void paintScheduleCell(QPainter& p, const QRectF& r, char kind);

}  // namespace nvr::client::screens::camera_settings
