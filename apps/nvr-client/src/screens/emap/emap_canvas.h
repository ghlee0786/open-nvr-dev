#pragma once
// E-map 평면도 판(S17-01 · S17-02 · S17-03) — 평면도 이미지(없으면 빈 판) · 하위 지역 핫스팟(점선) · 부채꼴(방향 · 시야각) ·
// 카메라 원(상태색 = 테마 토큰, 기호 ! ✕ ◆ 를 함께) · 이름표 · 선택 고리 · 이벤트 · 알람 깜박임.
//   보기: 원 클릭 = cameraClicked(미리보기), 원 끌기 = 카메라 MIME(그리드 칸에 놓기), 핫스팟 클릭 = hotspotClicked, 휠 = 확대.
//   편집: 원 끌기 = 위치 옮김(cameraMoved), 카메라 MIME(layout/mime.h)을 놓으면 camerasDropped.
// 깜박임은 켬 · 끔과 시스템 동작 줄이기(reducedMotion)를 따른다 — 깜박이지 않을 때는 고리를 늘 보인다.
// E2E · 시험용 동적 속성: cameraStates("id=ok|event|offline|alarm"), blinking, zoom, hasPlanImage, hotspotCount.
#include <optional>

#include <QImage>
#include <QList>
#include <QPointF>
#include <QString>
#include <QWidget>

#include "screens/emap/emap_logic.h"

class QTimer;

namespace nvr::client::screens::emap {

class EmapCanvas : public QWidget {
  Q_OBJECT
 public:
  struct Pin {
    QString id, name, note;  // note = 이름표 뒤 " · 모션 14:32"
    QPointF pos;             // 0~1
    std::optional<Cone> cone;
    Status status = Status::Ok;
    int number = 0;  // 원 안 번호(오른쪽 목록 순서)
  };
  struct Spot {
    Hotspot hotspot;
    QString name;
    MapSummary summary;
  };

  explicit EmapCanvas(QWidget* parent = nullptr);

  void setPlanImage(const QImage& image);  // 빈 이미지 = 빈 판
  bool hasPlanImage() const { return !image_.isNull(); }
  void setPins(const QList<Pin>& pins);
  QList<Pin> pins() const { return pins_; }
  void setSpots(const QList<Spot>& spots);
  void setSelected(const QString& camera);
  QString selected() const { return selected_; }
  void setEditing(bool on);
  void setShowCones(bool on);
  void setBlinkEnabled(bool on);
  void setReducedMotion(bool on);
  // 깜박이는 중인가(이벤트 · 알람 카메라가 있고 깜박임 켬 · 동작 줄이기 아님)
  bool blinking() const;
  void setZoom(double zoom);  // 0.5 ~ 4, 1 = 판에 맞춤
  double zoom() const { return zoom_; }

  // 위젯 좌표 ↔ 평면도 0~1
  QRectF planRect() const;
  QPointF toWidget(QPointF norm) const;
  QPointF toNorm(QPointF widget) const;
  // 시험 · 미리보기 자리: 원 가운데(없으면 nullopt)
  std::optional<QPoint> cameraCenter(const QString& camera) const;
  std::optional<QRect> spotRect(const QString& region) const;

 signals:
  void cameraClicked(const QString& camera);
  void hotspotClicked(const QString& region);
  void backgroundClicked();
  void cameraMoved(const QString& camera, QPointF pos);
  void camerasDropped(const QStringList& cameras, QPointF pos);
  void zoomChanged(double zoom);

 protected:
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dragMoveEvent(QDragMoveEvent* event) override;
  void dragLeaveEvent(QDragLeaveEvent* event) override;
  void dropEvent(QDropEvent* event) override;

 private:
  const Pin* pinAt(QPointF p) const;
  const Spot* spotAt(QPointF p) const;
  void refreshProps();
  void refreshTimer();

  QImage image_;
  QList<Pin> pins_;
  QList<Spot> spots_;
  QString selected_;
  bool editing_ = false, cones_ = true, blink_ = true, reduced_ = false;
  bool phase_ = true;  // 깜박임 켜진 반쪽
  double zoom_ = 1.0;
  QTimer* blink_timer_;
  // 누름 → 끌기 판정
  QString press_camera_;
  QPointF press_pos_;
  bool dragging_ = false;
  std::optional<QPointF> drag_pos_;  // 편집 중 옮기는 원 · 놓을 자리 표시(0~1)
};

}  // namespace nvr::client::screens::emap
