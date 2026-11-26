#pragma once
// 탭 순환 — 레이아웃의 rotation_enabled 가 켜져 있으면 활성 탭의 dwell_s 마다 순환에 든(in_rotation) 다음 탭으로 넘긴다.
// 멈춤(S2-06): pause_on_event 이고 처리 안 된 심각 알람이 있으면(setAlarmPending) 멈춘 채 다시 시작하지 않는다.
//   심각 알람이 모두 닫히면 그때부터 30초 동안 입력이 없어야 재개한다(디자인 Alarm.dc.html:48, 입력이 있으면 다시 30초).
//   pause_on_input(layout 의 live.pause_on_input, 없으면 켬)이면 마지막 키(창 단축키 포함) · 마우스 누름 · 휠 뒤 30초 동안 멈춘다. 순환을 켜는 입력은 세지 않는다.
//   이벤트(noteEvent — SSE event, 심각도 무관)의 카메라가 지금 순환 중인 화면(메인 지금 탭 · 창 순환이 켜졌으면 창이 띄운 탭)에
//   있으면 pause_on_event 일 때 30초 멈춘다. 멈춘 동안 온 이벤트로는 늘리지 않는다(이벤트가 잦은 현장에서도 넘어가게).
// 분리 창 각자 순환(layout live.rotate_windows, 없으면 끔): setWindows 로 받은 창마다 지금 탭의 dwell_s 뒤
//   순환에 든 다음 탭 중 메인 · 다른 창에 떠 있지 않은 것으로 넘긴다. 순환에서 뺀 탭을 띄운 창은 그대로. 멈춤은 메인과 같다.
//   이때 메인 순환도 창에 떠 있는 탭을 건너뛴다.
// 미리 연결(SB8): 넘기기 2초 전에 prefetchRequested(다음 탭), 멈추거나 다음 탭이 바뀌거나 넘어간 뒤에 prefetchEnded.
// 1초마다 tick — 시험은 tick() · noteInput() 을 직접 부른다.
#include <functional>

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

namespace nvr::client::layout {
class LayoutModel;
}

namespace nvr::client::screens::live {

class TabRotation : public QObject {
  Q_OBJECT
 public:
  static constexpr int kInputHoldS = 30;
  static constexpr int kPrefetchLeadS = 2;
  static constexpr int kEventHoldS = 30;

  // 분리 창 — tabs = 지금 창들이 띄운 탭, retarget(from, to) = 그 창이 to 를 띄우게(못 하면 false)
  struct Windows {
    std::function<QStringList()> tabs;
    std::function<bool(const QString& from, const QString& to)> retarget;
  };

  explicit TabRotation(layout::LayoutModel* model, QObject* parent = nullptr);

  bool enabled() const;
  // 켜져 있지만 심각 알람 때문에 멈춤
  bool held() const;
  // 켜져 있지만 사람 입력 때문에, 또는 심각 알람이 닫힌 뒤 30초를 기다리느라 멈춤
  bool inputHeld() const;
  // 켜져 있지만 이벤트가 와서 30초 멈춤
  bool eventHeld() const;
  void setWindows(Windows windows) { windows_ = std::move(windows); }
  int remainingSeconds() const { return remaining_; }
  // 꺼져 있으면 빈 문자열. "다음 탭까지 12초" · "순환 멈춤 · 심각 알람 처리 대기" · "순환 멈춤 · 입력 없으면 30초 뒤 재개"
  QString statusText() const;
  void setAlarmPending(bool pending);

 public slots:
  void tick();
  // 사람 입력이 있었다 — 앱 전체의 이벤트 필터가 부른다
  void noteInput();
  // 카메라 camera 의 이벤트가 왔다 — 라이브 화면이 SSE event 마다 부른다
  void noteEvent(const QString& camera);

 signals:
  void statusChanged();
  void prefetchRequested(const QString& tab);
  void prefetchEnded();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void restart();
  // 보이는 글 · 경고가 바뀌었을 때만 statusChanged
  void emitStatus();
  // 순환에 든 다음 탭(없으면 빈 문자열)
  QString nextTab() const;
  // from 다음의 순환 탭 중 used 에 없는 것(없으면 빈 문자열)
  QString nextFreeTab(const QString& from, const QStringList& used) const;
  bool rotateWindows() const;
  QStringList windowTabs() const;
  void tickWindows();
  // 메인 지금 탭 · (창 순환 중이면) 창이 띄운 탭에 camera 가 있다
  bool onScreen(const QString& camera) const;
  void maybePrefetch();
  // 미리 연결을 버린다. 이미 그 탭으로 넘어왔으면 그리드가 이어받는 중이므로 두고, 다음 tick 이 끝낸다.
  void cancelPrefetch();

  layout::LayoutModel* model_;
  QTimer timer_;
  int remaining_ = 0;
  int input_hold_ = 0;  // 입력 · 알람 닫힘 뒤의 멈춤이 풀릴 때까지 남은 초
  bool after_alarm_ = false;  // 알람이 닫힌 뒤의 30초 — pause_on_input 을 꺼도 기다린다
  int event_hold_ = 0;        // 이벤트 뒤의 멈춤이 풀릴 때까지 남은 초
  Windows windows_;
  QHash<QString, int> window_remaining_;  // 창이 띄운 탭 → 넘기기까지 남은 초
  bool alarm_pending_ = false;
  bool was_enabled_ = false;
  QString prefetch_tab_;
  QString shown_;
  bool shown_held_ = false;
};

}  // namespace nvr::client::screens::live
