#pragma once
// 라이브 작업 공간 아래 타임라인 — 활성 탭 카메라들의 오늘(이 PC 표준시 0~24시) 녹화 레인 · 이벤트 깃발 · 재생 헤드(지금).
// 탭 · 그리드가 바뀌면, 그리고 30초마다 GET /api/v1/recordings/timeline 으로 다시 받는다.
// 깃발을 누르면 그 카메라 · 시각으로, 빈 곳을 누르면 탭 카메라 전부 · 그 시각으로 openRequested(→ playback.open).
// 처음에는 머리 줄("▸ 타임라인")만 보인다 — 캔버스 S1 에는 아래 타임라인이 없어 그리드가 캔버스 높이를 갖게. 누르면 레인을 편다.
// objectName: 머리 줄 "S1-timeline-head" · 펴기/접기 "S1-timeline-toggle"(checked = 펼침) · 상태 틀 "S1-timeline"(속성 openedAt = 마지막으로 연 시각 μs) · 안의 TimelineWidget 은 "timeline".
#include <functional>

#include <QStringList>
#include <QTimer>
#include <QWidget>

class QToolButton;

namespace nvr::client::net {
class RestClient;
}
namespace nvr::client::layout {
class LayoutModel;
}
namespace nvr::client::timeline {
class RecordingIndexClient;
class TimelineWidget;
}  // namespace nvr::client::timeline
namespace nvr::client::ui::kit {
class ScreenState;
}

namespace nvr::client::screens::live {

class LiveTimeline : public QWidget {
  Q_OBJECT
 public:
  static constexpr int kRefreshMs = 30000;
  static constexpr int kMaxVisibleLanes = 4;  // 넘으면 레인을 스크롤한다
  static constexpr int kHeadHeight = 24;      // 머리 줄(접혔을 때의 높이)

  LiveTimeline(net::RestClient* rest, layout::LayoutModel* model, QWidget* parent = nullptr);

  void setCameraNames(std::function<QString(const QString&)> name);
  timeline::TimelineWidget* timeline() const { return timeline_; }
  ui::kit::ScreenState* state() const { return state_; }
  // 활성 탭의 카메라(행 우선, 겹침 없이)
  QStringList cameras() const;
  bool expanded() const { return expanded_; }

 public slots:
  void refresh();
  // 레인을 편다(false = 머리 줄만)
  void setExpanded(bool on);

 signals:
  void openRequested(const QStringList& cameras, qint64 at_us);

 private:
  void open(const QStringList& cameras, qint64 at_us);
  void tick();

  net::RestClient* rest_;
  layout::LayoutModel* model_;
  timeline::RecordingIndexClient* index_;
  std::function<QString(const QString&)> name_;
  ui::kit::ScreenState* state_;
  QToolButton* toggle_ = nullptr;
  bool expanded_ = false;
  timeline::TimelineWidget* timeline_;
  QTimer refresh_timer_, clock_;
  QStringList shown_;  // 지금 레인의 카메라
  quint64 gen_ = 0;    // 늦게 온 응답을 버린다
};

}  // namespace nvr::client::screens::live
