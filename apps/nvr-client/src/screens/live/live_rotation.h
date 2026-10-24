#pragma once
// 탭 순환 — 레이아웃의 rotation_enabled 가 켜져 있으면 활성 탭의 dwell_s 마다 순환에 든(in_rotation) 다음 탭으로 넘긴다.
// pause_on_event 이고 처리 안 된 심각 알람이 있으면(setAlarmPending) 멈춘 채 다시 시작하지 않는다.
// 1초마다 tick — 시험은 tick() 을 직접 부른다.
#include <QObject>
#include <QString>
#include <QTimer>

namespace nvr::client::layout {
class LayoutModel;
}

namespace nvr::client::screens::live {

class TabRotation : public QObject {
  Q_OBJECT
 public:
  explicit TabRotation(layout::LayoutModel* model, QObject* parent = nullptr);

  bool enabled() const;
  // 켜져 있지만 심각 알람 때문에 멈춤
  bool held() const;
  int remainingSeconds() const { return remaining_; }
  // 꺼져 있으면 빈 문자열. "다음 탭까지 12초" · "순환 멈춤 · 심각 알람 처리 대기"
  QString statusText() const;
  void setAlarmPending(bool pending);

 public slots:
  void tick();

 signals:
  void statusChanged();

 private:
  void restart();

  layout::LayoutModel* model_;
  QTimer timer_;
  int remaining_ = 0;
  bool alarm_pending_ = false;
};

}  // namespace nvr::client::screens::live
