#pragma once
// 라이브 작업 공간 조립 — 조립이 만든 LivePage 에 도구줄 · 서버 전환 배너(주 창 위쪽) · 아래 타임라인 · 오른쪽 이벤트/PTZ 도크
// · 상태 표시줄 항목 · 탭 순환 · 탭 닫기 되돌리기 · 의도(live.focusCamera)를 붙인다. 화면 기반(ScreenContext · ScreenHost)만 쓴다.
//   [편집] → grid.edit {tab} · [검색 · 명령] → palette.open(없으면 명령 팔레트 동작) · 분리 → window.detach.next
//   이벤트 · 깃발 · 타임라인 → playback.open {cameras, at_us} · 알람 연결 이벤트 [확인] → alarm.resolve
//   · [시스템 상태] → system.health
// 동작: live.undo(Ctrl+Z, 마지막 되돌리기 토스트) · live.events.toggle(Ctrl+E).
#include <map>

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include "screens/screen_context.h"

class QDockWidget;
class QToolBar;

namespace nvr::client::layout {
struct Tab;
}
namespace nvr::client::net {
struct SseEvent;
}
namespace nvr::client::ui::kit {
class Toast;
}

namespace nvr::client::screens::live {

class EventPanel;
class FailoverBanner;
class LivePage;
class LiveStatusBar;
class LiveTimeline;
class LiveToolbar;
class PtzPanel;
class TabRotation;

class LiveScreen : public QObject {
  Q_OBJECT
 public:
  LiveScreen(const ScreenContext& ctx, LivePage* page, QObject* parent = nullptr);

  LiveToolbar* toolbar() const { return toolbar_; }
  FailoverBanner* banner() const { return banner_; }
  EventPanel* events() const { return events_; }
  PtzPanel* ptz() const { return ptz_; }
  LiveTimeline* timeline() const { return timeline_; }
  LiveStatusBar* status() const { return status_; }
  TabRotation* rotation() const { return rotation_; }
  QDockWidget* eventsDock() const { return dock_; }
  // 마지막 탭 닫기 토스트(닫혔으면 nullptr)
  ui::kit::Toast* lastUndo() const;

  void setEventsOpen(bool open);
  bool eventsOpen() const { return events_open_; }
  // 그 카메라가 있는 탭(활성 탭 먼저)으로 가서 칸을 고른다. 어느 탭에도 없으면 활성 탭의 첫 빈 칸에 놓는다.
  void focusCamera(const QString& camera);
  QString cameraName(const QString& camera) const;

 private:
  void onTabClosed(const layout::Tab& tab, int index, bool active);
  void onSessionState();
  void onSse(const net::SseEvent& ev);
  void fetchCameras();
  void pollHealth();
  void refreshStatus();
  void refreshTabStatus();
  void applyWorkspace();
  void trigger(const char* action_id);

  ScreenContext ctx_;
  LivePage* page_;
  LiveToolbar* toolbar_;
  FailoverBanner* banner_;
  EventPanel* events_;
  PtzPanel* ptz_;
  LiveTimeline* timeline_;
  LiveStatusBar* status_;
  TabRotation* rotation_;
  QToolBar* banner_bar_;
  QToolBar* controls_bar_;
  QDockWidget* dock_ = nullptr;
  QPointer<ui::kit::Toast> undo_;
  std::map<QString, QString> names_;  // GET /api/v1/cameras id → name
  bool events_open_ = true;
  qint64 saved_us_ = 0;
  QTimer health_timer_, tiles_timer_;
};

}  // namespace nvr::client::screens::live
