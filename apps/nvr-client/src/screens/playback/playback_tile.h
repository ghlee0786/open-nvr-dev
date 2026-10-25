#pragma once
// 재생 타일 — 영상 + 위 이름 줄(이름 · 재생/멈춤 아이콘 + 배속) · 가운데 상태 글(불러오는 중 · 녹화 없음 · 다음 녹화 …)
// · 왼쪽 아래 ms 시각 · 오른쪽 아래 코덱/해상도. 고른 타일은 파란 2px 테두리.
// 디지털 줌(S4-05 · Z): 영상 위젯을 타일보다 크게 놓아 가운데를 키운다(1 · 2 · 4배, 서버 요청 없음).
// 카메라를 끌어 놓으면 cameraDropped, 누르면 activated, 두 번 누르면 maximizeRequested.
// E2E 용: objectName "S4-07-<n>"(1부터) · property("playState") = tileStateId · property("camera") · property("zoom").
#include <QImage>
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
  // 화면이 아는 그날 사정(예: "이 날 녹화 없음") — 비어 있지 않으면 불러오는 중 · 공백 · 끝 대신 가운데에 보인다.
  // 다음 setStatus 부터 반영된다.
  void setDayNote(const QString& note) { day_note_ = note; }
  // 화면 전체 사정(예: 서버 전환 중 · 정지 화면) — 비어 있지 않으면 상태와 상관없이 가운데에 보인다(다음 setStatus 부터).
  // icon 은 res/icons 이름(예: "arrows-clockwise") — 글꼴 글리프 대신 글 앞에 아이콘으로 그린다(디자인 시스템 7절).
  void setBlockNote(const QString& note, const QString& icon = {}) {
    block_note_ = note;
    block_icon_ = icon;
  }
  // 1 · 2 · 4 — 그 밖의 값은 1
  void setZoom(int factor);
  int zoom() const { return zoom_; }
  QString centerText() const;
  // 가운데 글 앞 아이콘 이름(없으면 빈 값) — 시험용
  QString centerIcon() const;
  QString timeText() const;
  QString speedText() const;
  video::VideoWidget* video() const { return video_; }
  // 지금 보이는 영상(줌 반영) — 스냅샷용. 영상이 없으면 빈 그림.
  QImage videoImage();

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
  bool paused_ = false;
  int zoom_ = 1;
  QString day_note_;
  QString block_note_;
  QString block_icon_;
  QString center_icon_name_;
  video::VideoWidget* video_;
  QWidget* head_;
  QLabel* name_;
  QLabel* state_icon_;
  QLabel* speed_;
  QWidget* center_box_;   // 가운데 상태 띠(vov) — 아이콘 + 글
  QLabel* center_icon_;
  QLabel* center_;
  QLabel* osd_;
  QLabel* codec_;
  QLabel* zoom_chip_;
};

}  // namespace nvr::client::screens::playback
