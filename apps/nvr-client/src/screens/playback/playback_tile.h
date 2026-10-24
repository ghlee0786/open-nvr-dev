#pragma once
// 재생 타일 — 영상 + 위 이름 줄(이름 · ▶ 배속) · 가운데 상태 글(불러오는 중 · 녹화 없음 · 다음 녹화 …)
// · 왼쪽 아래 ms 시각 · 오른쪽 아래 코덱/해상도. 고른 타일은 파란 2px 테두리.
// 카메라를 끌어 놓으면 cameraDropped, 누르면 activated, 두 번 누르면 maximizeRequested.
// E2E 용: objectName "S4-07-<n>"(1부터) · property("playState") = tileStateId · property("camera").
#include <QString>
#include <QWidget>

#include "screens/playback/playback_engine.h"

class QLabel;

namespace nvr::client::video {
class LivePipeline;
class VideoWidget;
}  // namespace nvr::client::video

namespace nvr::client::screens::playback {

class PlaybackTile : public QWidget {
  Q_OBJECT
 public:
  explicit PlaybackTile(int index, QWidget* parent = nullptr);

  int index() const { return index_; }
  // 카메라가 없는 칸이면 status.camera 가 비어 있다
  void setStatus(const TileStatus& status, const QString& name);
  void setPipeline(video::LivePipeline* pipeline);
  void setSelected(bool selected);
  bool isSelected() const { return selected_; }
  QString centerText() const;
  QString timeText() const;
  video::VideoWidget* video() const { return video_; }

 signals:
  void activated(int index);
  void maximizeRequested(int index);
  void cameraDropped(int index, QStringList cameras);

 protected:
  void resizeEvent(QResizeEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void dragEnterEvent(QDragEnterEvent* event) override;
  void dropEvent(QDropEvent* event) override;

 private:
  void restyle();
  void place();

  int index_;
  bool selected_ = false;
  video::VideoWidget* video_;
  QWidget* head_;
  QLabel* name_;
  QLabel* speed_;
  QLabel* center_;
  QLabel* osd_;
  QLabel* codec_;
};

}  // namespace nvr::client::screens::playback
