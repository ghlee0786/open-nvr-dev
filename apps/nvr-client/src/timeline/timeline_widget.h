#pragma once
// 타임라인 — 배율 버튼(24h~1m) · 시각 눈금 · 카메라별 레인(연속 · 이벤트 녹화 · 공백 빗금) · 이벤트 깃발(심각도 기호 ·
// 묶음 숫자) · 북마크 · 재생 헤드. 메인 작업 공간 아래와 재생 화면이 같이 쓴다.
//   클릭 = 그 시각으로 이동(seekRequested) · 재생 헤드나 눈금 줄을 끌기 = 이동(놓을 때 한 번) · 레인 위 끌기 = 구간 선택
//   (rangeSelected — 내보내기 · 다운로드 구간) · 깃발 클릭 = flagActivated · 휠 = 배율.
// objectName: 위젯 "timeline" · 그리는 면 "timelineCanvas" · 배율 버튼 "timelineScale-24h" …(쓰는 화면이 바꿔도 된다).
#include <QList>
#include <QString>
#include <QTimeZone>
#include <QWidget>

#include "timeline/timeline_model.h"

class QButtonGroup;

namespace nvr::client::timeline {

class TimelineCanvas;

class TimelineWidget : public QWidget {
  Q_OBJECT
 public:
  explicit TimelineWidget(QWidget* parent = nullptr);

  // 전체 범위(보통 고른 날의 0~24시). 24h 배율은 이 범위 전체를 보인다.
  void setRange(qint64 from_us, qint64 to_us);
  void setScale(Scale scale);
  void setLanes(const QList<Lane>& lanes);
  void setFlags(const QList<Flag>& flags);
  void setBookmarks(const QList<Bookmark>& bookmarks);
  // 0 이하면 재생 헤드를 그리지 않는다. 끄는 동안 들어온 값은 놓은 뒤에 반영된다.
  void setPlayhead(qint64 at_us);
  // 눈금 표준시(기본 이 PC). 시험이 zone 을 고정한다.
  void setTimeZone(const QTimeZone& zone);
  void clearSelection();

  qint64 rangeFrom() const { return from_; }
  qint64 rangeTo() const { return to_; }
  Scale scale() const { return scale_; }
  qint64 playhead() const { return playhead_; }
  const QList<Lane>& lanes() const { return lanes_; }
  const QList<Flag>& flags() const { return flags_; }
  const QList<Bookmark>& bookmarks() const { return bookmarks_; }
  QTimeZone timeZone() const { return zone_; }
  Window window() const;
  // 끌어서 고른 구간(없으면 {0,0})
  Window selection() const { return selection_; }
  QWidget* canvas() const;
  // 그리는 면 좌표의 레인 영역(눈금 줄 아래 · 이름 칸 오른쪽)
  QRect laneArea() const;
  double xForTime(qint64 t) const;
  qint64 timeAtX(double x) const;
  // 그리는 면 좌표의 깃발 묶음(레인 하나씩)
  QList<FlagCluster> clustersForLane(int lane) const;

  // 레이아웃 치수(논리 px) — 와이어프레임 캔버스 값
  static constexpr int kLabelWidth = 140;
  static constexpr int kRightPad = 10;
  static constexpr int kRulerHeight = 24;
  static constexpr int kLaneHeight = 36;
  static constexpr int kBottomPad = 6;
  static constexpr int kFlagGapPx = 10;  // 이보다 가까운 깃발은 묶는다

 signals:
  void seekRequested(qint64 at_us);
  void rangeSelected(qint64 s, qint64 e);
  void flagActivated(const nvr::client::timeline::Flag& flag);
  void scaleChanged(nvr::client::timeline::Scale scale);

 private:
  friend class TimelineCanvas;
  void changeScale(Scale scale);  // 사용자가 바꿈 — scaleChanged 를 낸다
  void syncButtons();

  qint64 from_ = 0, to_ = 0;
  Scale scale_ = Scale::H24;
  QList<Lane> lanes_;
  QList<Flag> flags_;
  QList<Bookmark> bookmarks_;
  qint64 playhead_ = 0;
  qint64 pending_playhead_ = -1;  // 끄는 동안 들어온 setPlayhead
  QTimeZone zone_ = QTimeZone::systemTimeZone();
  Window selection_;
  Window frozen_;  // 끄는 동안 보이는 구간을 고정(가운데 맞추기로 화면이 따라 움직이지 않게)
  bool dragging_ = false;
  QButtonGroup* buttons_;
  TimelineCanvas* canvas_;
};

}  // namespace nvr::client::timeline
