#pragma once
// E-map 평면도 판(S17-01 · S17-02 · S17-03) — 지도 틀(ch 바탕 · ln 테두리 · 둥근 모서리 8) 안에
// 평면도 이미지(없으면 빈 판) · 하위 지역 핫스팟(점선, 평면도가 없는 지도는 건물 상자) · 부채꼴(방향 · 시야각) ·
// 카메라 원(상태색 = 테마 토큰, 기호 ! ✕ ◆ 를 함께) · 이름표 · 선택 고리 · 이벤트 · 알람 깜박임.
//   보기: 원 클릭 = cameraClicked(미리보기), 원 끌기 = 카메라 MIME(그리드 칸에 놓기), 핫스팟 클릭 = hotspotClicked, 휠 = 확대.
//   편집: 원 끌기 = 위치 옮김(cameraMoved), 카메라 MIME(layout/mime.h)을 놓으면 camerasDropped,
//         하위 지역 그리기(setDrawMode) 중 빈 곳 끌기 = 영역(hotspotDrawn, 0~1),
//         고른 카메라의 부채꼴 손잡이 끌기 = 끝 → 방향 · 거리, 양옆 → 시야각(coneEdited).
// 부채꼴은 캔버스 SVG 와 같은 이등변 삼각형(꼭짓점 = 카메라, 축 길이 = 거리) — 시야각 150° 이상만 호로 그린다.
// 상태 기호는 글꼴 글리프가 아니라 아이콘(statusIconName): 원 배지 · 이름표 · 건물 상자 "이벤트 n".
// 확대는 캔버스와 같은 걸음: + − 0.25 씩 0.75 ~ 2, 맞춤 = 1.
// 깜박임은 1Hz · 이벤트를 처음 본 뒤 최대 10초(디자인 시스템 6절 · T3), 켬 · 끔과 시스템 동작 줄이기를 따른다 —
// 깜박이지 않을 때는 고리를 늘 보인다.
// E2E · 시험용 동적 속성: cameraStates("id=ok|event|offline|alarm"), blinking, zoom, hasPlanImage, hotspotCount,
//   buildingView(하위 지역을 건물 상자로 그림), showCones, drawMode.
#include <functional>
#include <optional>

#include <QImage>
#include <QList>
#include <QMap>
#include <QPointF>
#include <QString>
#include <QWidget>

#include "screens/emap/emap_logic.h"

class QTimer;

namespace nvr::client::screens::emap {

class EmapCanvas : public QWidget {
  Q_OBJECT
 public:
  static constexpr double kZoomStep = 0.25, kMinZoom = 0.75, kMaxZoom = 2.0;
  static constexpr int kBlinkLimitMs = 10000;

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
    bool building = false;  // 평면도 없는 지도의 하위 지역 = 건물 상자(실선)
    QString detail;         // 건물 상자의 "카메라 n" 뒤 덧붙임(하위 지도 이름 · "평면도 없음") — 캔버스 bd.meta
  };

  explicit EmapCanvas(QWidget* parent = nullptr);

  void setPlanImage(const QImage& image);  // 빈 이미지 = 빈 판
  bool hasPlanImage() const { return !image_.isNull(); }
  void setPins(const QList<Pin>& pins);
  QList<Pin> pins() const { return pins_; }
  void setSpots(const QList<Spot>& spots);
  QList<Spot> spots() const { return spots_; }
  void setSelected(const QString& camera);
  QString selected() const { return selected_; }
  void setEditing(bool on);
  void setDrawMode(bool on);
  bool drawMode() const { return draw_; }
  void setShowCones(bool on);
  bool showCones() const { return cones_; }
  void setBlinkEnabled(bool on);
  void setReducedMotion(bool on);
  // 깜박임 시계(ms, 시험이 바꾼다). 비면 QDateTime 지금.
  void setClock(std::function<qint64()> clock) { clock_ = std::move(clock); }
  // 깜박이는 중인가(처음 본 지 10초 안의 이벤트 · 알람 카메라가 있고 깜박임 켬 · 동작 줄이기 아님)
  bool blinking() const;
  void setZoom(double zoom);  // 0.75 ~ 2, 1 = 판에 맞춤
  double zoom() const { return zoom_; }
  void zoomIn() { setZoom(zoom_ + kZoomStep); }
  void zoomOut() { setZoom(zoom_ - kZoomStep); }
  void zoomFit() { setZoom(1.0); }

  // 위젯 좌표 ↔ 평면도 0~1
  QRectF planRect() const;
  QPointF toWidget(QPointF norm) const;
  QPointF toNorm(QPointF widget) const;
  // 시험 · 미리보기 자리: 원 가운데(없으면 nullopt)
  std::optional<QPoint> cameraCenter(const QString& camera) const;
  std::optional<QRect> spotRect(const QString& region) const;
  // 부채꼴 손잡이 자리(S17-05): Tip = 축 끝(끌면 방향 · 거리), Left · Right = 먼 변 양 끝(끌면 시야각).
  // 손잡이는 편집 중 · 시야각 켬 · 고른(setSelected) 카메라에만 보이고 끌린다.
  enum class ConeHandle { Tip, Left, Right };
  std::optional<QPoint> coneHandle(const QString& camera, ConeHandle which) const;

 signals:
  void cameraClicked(const QString& camera);
  void hotspotClicked(const QString& region);
  void backgroundClicked();
  void cameraMoved(const QString& camera, QPointF pos);
  void camerasDropped(const QStringList& cameras, QPointF pos);
  void hotspotDrawn(const QRectF& rect);
  void coneEdited(const QString& camera, const Cone& cone);  // 손잡이 끌기(편집) — 끄는 동안 계속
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
  double coneLength(const Cone& cone) const;  // 축 길이(px) = 거리 × 판 긴 변
  std::optional<ConeHandle> handleAt(QPointF p) const;
  void dragHandle(QPointF at);
  bool pinBlinks(const Pin& pin) const;
  qint64 nowMs() const;
  void refreshProps();
  void refreshTimer();
  void paintSpot(QPainter& p, const Spot& s);

  QImage image_;
  QList<Pin> pins_;
  QList<Spot> spots_;
  QString selected_;
  bool editing_ = false, draw_ = false, cones_ = true, blink_ = true, reduced_ = false;
  bool phase_ = true;  // 깜박임 켜진 반쪽
  double zoom_ = 1.0;
  QTimer* blink_timer_;
  std::function<qint64()> clock_;
  QMap<QString, qint64> attention_since_;  // 카메라 → 이벤트 · 알람을 처음 본 시각(ms)
  // 누름 → 끌기 판정
  QString press_camera_;
  QPointF press_pos_;
  bool dragging_ = false;
  std::optional<QPointF> drag_pos_;    // 편집 중 옮기는 원 · 놓을 자리 표시(0~1)
  std::optional<QRectF> draw_rect_;    // 그리는 중인 하위 지역(0~1)
  std::optional<ConeHandle> handle_;   // 끄는 중인 부채꼴 손잡이
};

}  // namespace nvr::client::screens::emap
