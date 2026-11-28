#pragma once
// 라이브 작업 공간 조립 — 조립이 만든 LivePage 에 도구줄 · 서버 전환 배너(주 창 위쪽) · 아래 타임라인 · 오른쪽 이벤트/PTZ 도크
// · 상태 표시줄 항목 · 탭 순환 · 탭 닫기 되돌리기 · 의도(live.focusCamera)를 붙인다. 화면 기반(ScreenContext · ScreenHost)만 쓴다.
//   [편집] → grid.edit {tab} · [검색 · 명령] → palette.open(없으면 명령 팔레트 동작) · 분리 → window.detach.next
//   이벤트 · 깃발 · 타임라인 → playback.open {cameras, at_us} · 알람 연결 이벤트 [확인] → 알람 조치 메모 창(S1-19,
//   AlarmMemoDialog) — 그 창의 [알람 콘솔에서 열기] → alarm.resolve
// 조작 잠금(S1-18 덮개는 login 모듈의 LockManager 가 띄운다): lockChanged 를 받아 덮개 "S1-18" 이 있는 동안 setControlLocked(true)
//   — 도구줄 · 탭 바 · PTZ 를 막고(흐림), 이벤트 [확인] 은 "잠김", 그리드는 T13(타일 잠금). 영상 · 이벤트 · 상태는 그대로.
//   띠 모양 · 단계(닫힘 [잠금 해제] → 열림 비밀번호 · [취소] · [해제])와 도구줄 밀어 내기는 ControlLockBand(live_lock_band.h),
//   흐림(캔버스 dim = 불투명도 0.45)은 도구줄 · 탭 바 · 카메라 트리 · PTZ.
// 서버 전환: 배너(S1-17) 상태를 상태 표시줄 노드 표기(S1-16)와 메모 창에 함께 건넨다. 전환이 끝나면(전환됨) 새 노드의
//   GET /api/v1/cameras recording_state 로 타일 녹화 표시를 다시 채운다(T12 "확인 중" → ● REC).
// 탭 닫기(closeTab): 닫은 탭이 활성이었으면 첫 탭이 활성(캔버스 tab=t1) · 되돌리기 토스트는 그리드 아래 가운데(캔버스).
// 알람 조치 메모 창이 떠 있는 동안 주 창 위에 어두운 막(sh — 캔버스 memo 바탕) "S1-19-scrim".
// 동작: live.undo(Ctrl+Z, 마지막 되돌리기 토스트) · live.events.toggle(Ctrl+E).
#include <optional>
#include <map>

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include "screens/live/alarm_memo.h"  // QPointer<AlarmMemoDialog> 는 완전한 형이 있어야 한다
#include "screens/live/live_lock_band.h"  // QPointer<ControlLockBand> 도
#include "screens/screen_context.h"

class QDockWidget;
class QToolBar;

namespace nvr::client::layout {
struct Tab;
}
namespace nvr::client::gridview {
class GridView;
}
namespace nvr::client::net {
struct SseEvent;
}
namespace nvr::client::ui::kit {
class Toast;
}

namespace nvr::client::screens::live {

class ControlLockBand;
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
  // 열린 알람 조치 메모 창(S1-19, 없으면 nullptr)
  AlarmMemoDialog* memo() const { return memo_; }
  void openMemo(const LiveEvent& ev);
  void setControlLocked(bool locked);
  bool controlLocked() const { return locked_; }
  // 마지막 탭 닫기 토스트(닫혔으면 nullptr)
  ui::kit::Toast* lastUndo() const;

  // 로그아웃 — 앞 사용자의 실시간 이벤트 · 메모 창 · 되돌리기 토스트 · PTZ 카메라 · 카메라 이름을 비운다
  void signedOut();

  void setEventsOpen(bool open);
  bool eventsOpen() const { return events_open_; }
  // 그 카메라가 있는 탭(활성 탭 먼저)으로 가서 칸을 고른다. 어느 탭에도 없으면 활성 탭의 첫 빈 칸에 놓는다.
  void focusCamera(const QString& camera);
  QString cameraName(const QString& camera) const;
  // GET /cameras 의 effective_perms(없으면 nullopt — 아직 모름)
  std::optional<uint32_t> cameraPermissions(const QString& camera) const;
  // 마지막으로 저장한 라이브 스냅샷 파일(없으면 빈 글자)
  QString lastSnapshot() const { return last_snapshot_; }
  // 스냅샷 폴더(비면 그림 폴더/NVR — 시험은 임시 폴더를 준다)
  void setSnapshotDir(const QString& dir) { snapshot_dir_ = dir; }
  // 조작 잠금 띠 맞춤(잠기지 않았으면 nullptr)
  ControlLockBand* lockBand() const { return band_; }
  // 메모 창의 어두운 막(없으면 nullptr)
  QWidget* memoScrim() const { return scrim_; }

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private slots:
  // login 모듈 LockManager::lockChanged(이름으로 잇는다 — 다른 화면 모듈을 include 하지 않는다)
  void onLockChanged();
  void scheduleStatus();

 private:
  void applyRecording(gridview::GridView* grid);
  void centerToasts();
  void decorateEmptyTab(gridview::GridView* grid);
  void onTabClosed(const layout::Tab& tab, int index, bool active);
  void onSessionState();
  void onSse(const net::SseEvent& ev);
  void fetchCameras();
  void pollHealth();
  void refreshStatus();
  void refreshTabStatus();
  // 순환이 곧 넘길 탭의 타일들을 지금 그리드 크기로 미리 연결한다(SB8)
  void prefetchTab(const QString& tab);
  void applyWorkspace();
  void trigger(const char* action_id);
  // 라이브 단축키(C4 L2): I 인스턴트 리플레이 · S 스냅샷 · A 오디오 · Z 디지털 줌 — 고른 타일의 카메라로
  void instantReplay();
  // S1-10: 고른 카메라에 PLAYBACK 이 없으면 I(live.replay) 를 끄고 「재생 권한 필요」
  void updateReplayAction();
  void takeSnapshot();
  void zoomSelected();
  bool allows(const QString& camera, uint32_t bit) const;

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
  QPointer<AlarmMemoDialog> memo_;
  QPointer<QWidget> lock_cover_;
  QPointer<ControlLockBand> band_;
  QPointer<QWidget> scrim_;
  bool locked_ = false;
  std::map<QString, QString> names_;  // GET /api/v1/cameras id → name
  std::map<QString, uint32_t> perms_;  // GET /api/v1/cameras id → effective_perms
  QString last_snapshot_;
  QString snapshot_dir_;
  // GET /api/v1/cameras recording_state — 1 recording · 2 not_recording · 3 gap(since_us)
  std::map<QString, std::pair<int, qint64>> recording_;
  QTimer status_soon_;
  bool events_open_ = true;
  qint64 saved_us_ = 0;
  QTimer health_timer_, tiles_timer_;
};

}  // namespace nvr::client::screens::live
