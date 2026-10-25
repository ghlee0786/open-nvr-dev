#pragma once
// 재생 화면 타임라인(S4-11 레인 · S4-12 재생 위치 · 깃발) — 캔버스 Playback.dc.html 의 눈금 줄 · 레인 그대로:
//   왼쪽 150px = 카메라 이름 + 녹화 모드 부제, 레인 높이 36, 막대(15~27) · 바탕 줄(19~23, 불러오는 중이면 15~27 회색 자리),
//   빈 구간 원인 6종 무늬(playback_lanes.h) + 장애 공백 ⚠, 깃발 머리 = 심각도(◆ ▲ ●), 재생 위치 빨간 선(평상일 때만).
// 축척 단추(S4-10)는 화면이 전송 줄에 둔다 — setScale 과 scaleChanged 로 맞춘다.
//   클릭 = 그 시각으로(seekRequested) · 재생 위치나 눈금 줄 끌기 = 이동 · 레인 위 끌기 = 구간(rangeSelected)
//   · 깃발 클릭 = flagActivated · 휠 = 축척.
#include <QList>
#include <QTimeZone>
#include <QWidget>

#include "screens/playback/playback_lanes.h"
#include "timeline/timeline_model.h"

class QPainter;

namespace nvr::client::screens::playback {

// 구간 종류의 무늬(막대 · 범례 견본이 같이 쓴다) — 연속 lane · 이벤트 laneev · 장애 공백 rec 사선 · 스케줄 외 ln3 세로 줄 ·
// 권한 밖 ln3 면 · 다른 노드 acb 사선 + ac 테두리(캔버스 kinds)
void paintSpanFill(QPainter& p, SpanKind kind, const QRectF& rect);

class PlaybackTimeline : public QWidget {
  Q_OBJECT
 public:
  explicit PlaybackTimeline(QWidget* parent = nullptr);

  void setRange(qint64 from_us, qint64 to_us);
  void setScale(Scale scale);
  void setLanes(const QList<Lane>& lanes);
  void setFlags(const QList<timeline::Flag>& flags);
  void setBookmarks(const QList<timeline::Bookmark>& bookmarks);
  // 0 이하면 재생 위치를 그리지 않는다. 끄는 동안 들어온 값은 놓은 뒤에 반영된다.
  void setPlayhead(qint64 at_us);
  // 불러오는 중 — 레인마다 12px 회색 자리(rs) · 재생 위치 · 깃발 없음(캔버스 view=loading)
  void setLoading(bool loading);
  // 재생 위치 선을 그릴지(녹화 없는 날 · 불러오는 중이면 끔 — 캔버스 showPlayhead: normal)
  void setPlayheadShown(bool shown);
  // 오류 뒤 직전 값 — 레인 막대 · 깃발을 흐리게(45%) 그린다(공통 규칙 '오류 = 원인 + 다시 시도, 직전 값 흐리게 유지')
  void setStale(bool stale);
  bool stale() const { return stale_; }
  void setTimeZone(const QTimeZone& zone);
  void clearSelection();

  qint64 rangeFrom() const { return from_; }
  qint64 rangeTo() const { return to_; }
  Scale scale() const { return scale_; }
  qint64 playhead() const { return playhead_; }
  bool loading() const { return loading_; }
  // 지금 재생 위치 선이 그려지는가(값 · 표시 여부 · 불러오는 중을 모두 본 결과)
  bool playheadVisible() const;
  const QList<Lane>& lanes() const { return lanes_; }
  const QList<timeline::Flag>& flags() const { return flags_; }
  const QList<timeline::Bookmark>& bookmarks() const { return bookmarks_; }
  timeline::Window window() const;
  timeline::Window selection() const { return selection_; }
  // 예전 공용 타임라인과 같은 이름 — 그리는 면(이 위젯 자신)
  QWidget* canvas() { return this; }
  QRect laneArea() const;
  double xForTime(qint64 t) const;
  qint64 timeAtX(double x) const;
  QList<timeline::FlagCluster> clustersForLane(int lane) const;
  // 지금 축척의 눈금(끝 "24:00" 포함)
  QList<timeline::Tick> ticks() const;

  static constexpr int kLabelWidth = 150;  // 캔버스 padding-left 150(이름 칸 left -140 · 폭 130)
  static constexpr int kRightPad = 10;  // 범례 줄 · 위젯 오른쪽 안쪽(캔버스 padding-right 10)
  // 레인 오른쪽 끝 ~ 위젯 끝. 캔버스는 끝 눈금 글("24:00")이 칸 밖으로 넘쳐 보이지만 위젯은 넘칠 수 없으므로,
  // 눈금 글(왼쪽 4 + 글 폭)이 들어갈 만큼 둔다 — 끝 눈금 글을 빼지 않는다.
  static int laneRightPad();
  static constexpr int kRulerHeight = 24;
  static constexpr int kLaneHeight = 36;
  static constexpr int kBottomPad = 6;
  static constexpr int kFlagGapPx = 10;  // 이보다 가까운 깃발은 누르기 · 툴팁에서 하나로 묶는다(그림에는 숫자를 붙이지 않는다)

 signals:
  void seekRequested(qint64 at_us);
  void rangeSelected(qint64 s, qint64 e);
  void flagActivated(const nvr::client::timeline::Flag& flag);
  void scaleChanged(nvr::client::screens::playback::Scale scale);

 protected:
  void paintEvent(QPaintEvent* e) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  bool event(QEvent* e) override;

 private:
  enum class Drag { None, Playhead, Select, Flag };
  void relayout();
  qint64 clampToWindow(qint64 t) const;
  int laneAt(int y) const;
  int flagAt(const QPoint& p, timeline::FlagCluster* out) const;
  void paintLane(QPainter& p, int lane, const QRect& area);
  void paintSpan(QPainter& p, const Span& s, const QRectF& bar, double area_width);

  qint64 from_ = 0, to_ = 0;
  Scale scale_ = Scale::H24;
  QList<Lane> lanes_;
  QList<timeline::Flag> flags_;
  QList<timeline::Bookmark> bookmarks_;
  qint64 playhead_ = 0;
  qint64 pending_playhead_ = -1;
  bool loading_ = false;
  bool playhead_shown_ = true;
  bool stale_ = false;
  QTimeZone zone_ = QTimeZone::systemTimeZone();
  timeline::Window selection_;
  timeline::Window frozen_;
  bool dragging_ = false;
  Drag drag_ = Drag::None;
  QPoint press_;
  bool moved_ = false;
  timeline::FlagCluster pressed_flag_;
};

}  // namespace nvr::client::screens::playback

Q_DECLARE_METATYPE(nvr::client::screens::playback::Scale)
