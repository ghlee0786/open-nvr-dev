#pragma once
// 알람 콘솔(S16) — "창" 의 별도 창(도구 창 "alarm")에 뜨는 화면. objectName S16. 캔버스 Alarm.dc.html 의 배치를 따른다.
// 맨 위는 캔버스처럼 공용 AppBar(ui::AppBar 를 쓰기만 한다 — 테마 · 작업 공간 · 메뉴 · 사용자 메뉴의 교대 인계 · 로그아웃).
//   S16-00 머리: ◆ 알람 콘솔 · 대기 n · 내 담당 n · 오늘 처리 n · ● 실시간 수신(끊기면 ○ 수신 중단 n초 — 세션이 온라인이
//          아니거나 대기열을 받지 못함, 대기열은 마지막 값을 흐리게 둔다) · ⟳ 전환 중 · ?
//          · 순환 칩(S2-06: 꺼짐 · 멈춤 · 재개 n초 · 중) · ? · 소리 아이콘 · [라이브로]. 바로 아래 처리 알림 띠(✓ … · ✕).
//   S16-01 대기열(왼쪽 280): 심각도 → 오래된 순 · 대기 시간 · 담당자 · ×N 묶음
//          · ⇧ 상위 보고(서버 state escalated). 비면 "✓ 처리 대기 알람 없음".
//   S16-02 알람 영상(가운데 위): 심각도 칩 · 유형 · 카메라 · 번호 · 위치 · 내용 · [담당하기] / "누구 처리 중" [가져오기] / 내 담당
//          · 이벤트 재생(−5초 반복 재생 — AlarmReplay, 누르면 재생 화면) + 라이브(● REC) · 인접 카메라(라이브 칸만 바꾼다)
//   S16-03 대응 절차(가운데 아래 왼쪽): 규칙의 체크리스트 n/m — 언제든 체크(캔버스 sp.pick). 체크 내역은 조치 기록과 함께 보낸다.
//   S16-04 처리(가운데 아래 오른쪽): 담당 뒤에만 — 조치 메모(조치 완료 · 오경보 · 상위 보고 모두 필수, PRD R15) · 빠른 메모
//          · 조치 완료 · 오경보(확인) · 상위 보고 · 다음 알람
//   S16-05 알람 화면(오른쪽 280): 알람 모니터 [모니터 n | 없음] · 그림 · "모니터 n · 관제석 에 임시 레이어" · 모니터 배치 · 범례.
//          알람 모니터는 S3-05 지정(client.ini monitors/alarm_monitor 의 ScreenRef)을 지금 화면 목록에서 찾는다.
//   S16-06 교대 인계(오른쪽 아래): 미처리 · 내 담당 · 다음 근무자 · 인계 메모 → 확인 → 인계 확정(POST /handovers · 조작 잠금).
//          담당 알람이 남은 채 로그아웃하려 하면(requestLogout) 인계 칸에 "인계한 뒤 로그아웃" 을 띄우고 인계가 끝나면 logoutApproved.
// 담당(alarm.ack) = POST /alarms/{id}/claim. 모두 확인(alarm.ack_all) = 확인 안 한 ● 보통(정보) 알람만 담당 — 영향 범위 + 사유
// + 2차 확인(◆ 심각 · ▲ 높음은 하나씩). 처리 = POST /alarms/{id}/resolve {memo, sop}(오경보면 result:"false_alarm")
// · …/escalate {memo}. 조치 메모가 없으면 어느 처리도 보내지 않는다(메모 필수 규칙의 우회 경로 없음).
// 서버에 알람이 없으면(GET /alarms 404 · 405 · 501) 이벤트 대체 모드: 미확인 이벤트를 60초 묶음 알람으로 보이고, 담당은 이 관제석에서만,
// 조치 완료 · 오경보 = 묶음의 이벤트를 모두 POST /events/{id}/ack {memo}, 가져오기 · 상위 보고는 서버 준비 중(비활성 + 툴팁).
// 서버 전환 중(재로그인 · 연결 끊김)에 보낸 담당 · 처리는 지우지 않고 모아 두었다가 sessionRestored 뒤 다시 보낸다.
// 그 밖의 저장 실패는 메모를 그대로 두고 띠에 [다시 시도] [버리기].
#include <functional>
#include <map>
#include <optional>
#include <vector>

#include <QList>
#include <QPointer>
#include <QString>
#include <QVariantMap>
#include <QWidget>

#include "monitors/screen_ref.h"
#include "net/session_manager.h"
#include "screens/alarm/alarm_logic.h"

class QCheckBox;
class QComboBox;
class QDialog;
class QFrame;
class QGridLayout;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QScreen;
class QStackedWidget;
class QTimer;
class QToolButton;
class QVBoxLayout;
class QHBoxLayout;

namespace nvr::client::net {
class RestClient;
class SessionManager;
struct ApiResult;
struct SseEvent;
}  // namespace nvr::client::net
namespace nvr::client::gridview {
class ILiveSource;
class LiveHandle;
}  // namespace nvr::client::gridview
namespace nvr::client::video {
class VideoWidget;
}
namespace nvr::client::ui::kit {
class ScreenState;
}
namespace nvr::client::ui {
class AppBar;
}
namespace nvr::client::layout {
class LayoutModel;
}

namespace nvr::client::screens::alarm {

class SymLabel;
class SopRow;
class MonitorDiagram;
class AlarmReplay;

class AlarmConsole : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 내 사용자 이름 · 서버 전환 · SSE. 없으면 user 를 쓴다(시험).
    gridview::ILiveSource* live = nullptr;   // 라이브 칸. 없으면 "영상 없음".
    QString user;
    std::function<qint64()> now;  // UTC μs(시험용). 없으면 지금
    int reload_ms = 15000;        // SSE 가 없을 때도 대기열이 늦지 않게 다시 받는 주기
    int sound_ms = 3000;
    int blink_ms = 500;
    // 소리 · 깜빡임 · 알람 모니터 켜기를 남기고 S3-05 알람 모니터(monitors/alarm_monitor)를 읽는 client.ini. 비면 남기지 않는다.
    QString settings_path;
    layout::LayoutModel* model = nullptr;  // 탭 순환 켜짐 · pause_on_event(순환 칩). 없으면 멈춤 · 재개 대기만 보인다
    QString station;                       // 관제석 이름. 비면 client.ini station/name → 이 PC 이름
    // 지금 연결된 화면(시험용). 없으면 QGuiApplication::screens() 를 monitors::describe 로
    std::function<std::vector<monitors::ScreenRef>()> screens;
    // 전역 권한(시험용). 없으면 session->hasGlobalPermission, session 도 없으면 모두 있음
    std::function<bool(const QString&)> has_permission;
    bool app_bar = true;  // 맨 위 AppBar(캔버스 72px). 설치가 메뉴 · 작업 공간을 잇는다
    // 알람 반복 재생 엔드포인트(시험용). 없으면 session 으로(AlarmReplay::sessionEndpoint), session 도 없으면 재생하지 않는다.
    std::function<void(const QString&, const QString&, qint64, qint64,
                       std::function<void(std::optional<net::MediaEndpoint>, net::ApiError)>)>
        replay_endpoint;
  };
  enum class Mode { Unknown, Alarms, Events };
  enum class Close { Done, FalseAlarm, Escalate };
  enum class Handover { Idle, Confirm, Sending, Done };

  explicit AlarmConsole(Deps deps, QWidget* parent = nullptr);
  ~AlarmConsole() override;

  void reload();
  Mode mode() const { return mode_; }
  const QList<Alarm>& queue() const { return queue_; }
  int todayCount() const { return today_; }
  QString selected() const { return selected_; }
  // q.pick — 고르면 메모 오류 · 오경보 확인을 지우고 라이브 칸을 알람 카메라로 되돌린다
  void select(const QString& id);
  // alarm.resolve — alarm_id → event → camera 순으로 찾아 고르고 조치 메모에 포커스. 아직 대기열에 없으면 받은 뒤에.
  void focusAlarm(const QString& alarm_id, const QString& event_id, const QString& camera);
  // next — 다음 대기 알람(끝이면 처음으로)
  void selectNext();

  // claim — 고른 알람 담당하기(alarm.ack)
  void acknowledge();
  // claim — 고른 알람이 다른 사람 담당이면 가져온다(서버가 감사에 남긴다)
  void takeOver();
  // alarm.ack_all — ● 보통(정보) 알람만. 영향 범위 + 사유 + 2차 확인. 확인할 것이 없으면 nullptr. 창은 닫힐 때 스스로 지워진다.
  QDialog* askAckAll();
  void ackAll(const QString& reason);
  // resolve · doFalse · escalate — 조치 메모가 없으면 false(메모 오류 표시). 오경보는 askFalseAlarm 의 확인을 거친 뒤 부른다.
  bool closeSelected(Close how);
  // askFalse — 메모가 없으면 열지 않고 메모 오류, 있으면 "▲ 오경보로 닫을까요?"
  void askFalseAlarm();
  void cancelFalseAlarm();
  bool falseAsking() const { return false_ask_; }
  bool memoErrorShown() const { return memo_err_; }

  // sp.pick — 대응 절차 i 번째 체크 반전
  void toggleSop(int index);
  QList<bool> sopChecks() const;
  // qk.pick — 빠른 메모 덧붙이기
  void addQuickMemo(int index);
  // nb.pick — 라이브 칸 카메라(0 = 알람 카메라)
  void pickNearby(int index);
  int nearbyIndex() const { return live_index_; }
  QString liveCamera() const;

  // 처리 알림 띠(✓ …) — closeToast 로 닫는다
  QString toastText() const { return toast_; }
  void closeToast();

  // toggleSound
  void setSoundEnabled(bool on);
  bool soundEnabled() const { return sound_on_; }
  void toggleSound() { setSoundEnabled(!sound_on_); }
  void setBlinkEnabled(bool on);
  bool blinkEnabled() const { return blink_on_; }
  // 소리를 내야 하는가 — 소리 켬 · 확인 안 한 ◆ 심각 알람이 있음
  bool soundActive() const;
  // 깜빡여야 하는가 — 깜빡임 켬 · 확인 안 한 알람이 있음
  bool blinking() const;
  int soundCount() const { return sounds_; }

  // monSet · monNone — 알람 모니터 쓰기 · 없음(주 창 위 팝업). 모니터는 S3-05 지정(client.ini monitors/alarm_monitor).
  void setAlarmMonitorOn(bool on);
  bool alarmMonitorOn() const { return mon_on_; }
  // S3-05 로 지정한 알람 모니터가 있는가(연결과 상관없이)
  bool alarmMonitorAssigned() const;
  // 지정한 알람 모니터의 번호(1부터, 지금 화면 목록에서 찾은 위치 — 못 찾으면 기억한 번호). 지정이 없으면 0
  int alarmMonitorNumber() const;
  // 지정한 알람 모니터가 연결되어 있는가(연결 안 됐으면 주 창 위 팝업으로 바뀐다)
  bool alarmMonitorConnected() const;
  // 알람 화면을 띄울 모니터 — 지정했고 연결되어 있으면 그 화면, 아니면 nullptr(주 창 위 팝업)
  QScreen* alarmScreen() const;
  QString stationName() const;

  // hoAsk · hoCancel · hoDo — 교대 인계
  void askHandover();
  void cancelHandover();
  void doHandover();
  Handover handover() const { return ho_; }
  // 로그아웃하려 한다 — 내 담당이 없으면 바로 logoutApproved, 있으면 인계 칸에 "인계한 뒤 로그아웃" 을 띄우고
  // 인계가 끝나면 logoutApproved(아직 대기열을 못 받았으면 받은 뒤 판단한다)
  void requestLogout();
  void cancelLogout();
  bool logoutPending() const { return logout_wanted_; }
  // 인계 메모 칸에 포커스(사용자 메뉴의 "교대 인계")
  void focusHandover();

  // 알람 반복 재생(왼쪽 영상 칸)
  AlarmReplay* replay() const { return replay_player_; }
  // 라이브 칸 카메라가 녹화 중인가(● REC)
  bool liveRecording() const;

  // 서버 전환 중 — 머리에 "전환 중", 보내는 담당 · 처리는 모아 둔다
  void setSwitching(bool on);
  bool switching() const { return switching_; }
  // 실시간 수신 — 세션이 온라인이 아니거나(전환 · 로그아웃) 대기열을 받지 못하면(연결 실패) 끊김. 끊긴 동안 머리는
  // "○ 수신 중단 n초", 대기열은 마지막 값을 흐리게 둔다(오류 띠 · 다시 시도).
  bool receiving() const { return receiving_; }
  ui::AppBar* appBar() const { return app_bar_; }
  // 다시 로그인됨 — 모아 둔 것을 보내고 대기열을 다시 받는다
  void onSessionRestored();
  int pendingSends() const { return static_cast<int>(pending_.size()); }
  void handleSse(const net::SseEvent& ev);
  void showFailoverNotice();  // 이중화 전환 뒤 — 처리 중이던 알람을 다시 확인하라는 안내(닫기 가능)

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);
  // 확인 안 한 새 ◆ 심각 알람이 왔다(설치가 창을 앞으로 · 알람 모니터로 띄운다)
  void criticalArrived();
  // requestLogout 이 통과했다(내 담당 없음 · 인계 끝) — 설치가 세션을 끝낸다
  void logoutApproved();

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  struct Send {
    enum class Kind { Claim, Done, FalseAlarm, Escalate } kind;
    Alarm alarm;
    QString memo;
    QList<SopItem> sop;
  };

  QWidget* buildHead();
  QWidget* buildToast();
  QWidget* buildQueue();
  QWidget* buildCenter();
  QWidget* buildVideo();
  QWidget* buildSop();
  QWidget* buildProcess();
  QWidget* buildSide();

  qint64 now() const;
  QString me() const;
  QString cameraName(const QString& id) const;
  QString cameraPlace(const QString& id) const;
  Alarm* find(const QString& id);
  const Alarm* current() const;
  bool isMine(const Alarm& a) const;
  bool canProcess(const Alarm& a) const;

  void loadCameras();
  void loadUsers();
  void loadQueue();
  void loadToday();
  void applyQueue(QList<Alarm> alarms);
  void upsert(const Alarm& a);
  void rebuildRows();
  void refreshHead();
  void refreshCenter();
  void refreshSop();
  void refreshProcess();
  void refreshSide();
  void refreshBlink();
  void refreshMemoError();
  void tickSound();
  void applyPendingFocus();
  void showToast(const QString& text);

  void send(Send s);
  void finish(const Send& s);
  void failed(const Send& s, const net::ApiResult& r);
  void setSaveState(const QString& state, const QString& text);
  void flushPending();

  void openLive();
  void closeLive();
  void openReplay();
  void refreshReplay();
  void refreshRec();
  void evaluateLogout();
  int mineCount() const;
  void saveSettings() const;
  void setReceiving(bool on);
  void noteLoad(const net::ApiResult& r);  // 대기열 응답으로 수신 상태를 정한다
  bool hasPermission(const QString& perm) const;
  std::optional<monitors::ScreenRef> assignedMonitor() const;
  std::vector<monitors::ScreenRef> currentScreens() const;

  Deps deps_;
  Mode mode_ = Mode::Unknown;
  QList<Alarm> queue_;
  std::map<QString, QString> camera_names_, camera_places_;
  std::map<QString, bool> recording_;         // 카메라 id → 녹화 중(카메라 목록 recording_state · SSE recording_state)
  std::map<QString, QString> memos_;          // 알람 id → 쓰다 만 조치 메모(고르는 알람이 바뀌어도 남긴다)
  std::map<QString, QList<bool>> sops_;       // 알람 id → 대응 절차 체크
  QString selected_;
  struct Focus {
    QString alarm, event, camera;
  };
  std::optional<Focus> pending_focus_;
  QList<Send> pending_;       // 서버 전환 중이라 못 보낸 것(다시 로그인되면 보낸다)
  std::optional<Send> fail_;  // 마지막 저장 실패(다시 시도 · 버리기)
  int busy_ = 0;
  int today_ = 0;
  int sounds_ = 0;
  int generation_ = 0;
  int live_index_ = 0;
  bool loading_ = false;
  bool sound_on_ = true, blink_on_ = true, mon_on_ = true;
  bool blink_phase_ = false;
  bool switching_ = false;
  bool receiving_ = true;
  bool false_ask_ = false;
  bool memo_err_ = false;
  bool logout_wanted_ = false;
  QString toast_;
  qint64 failover_notice_us_ = 0;  // 마지막 전환 안내 시각(같은 전환에 겹친 신호는 한 번만)
  Handover ho_ = Handover::Idle;
  QString ho_to_name_, ho_done_text_, ho_error_;
  qint64 stalled_since_us_ = 0;      // 수신이 끊긴 때(now())
  qint64 last_input_us_ = -1;        // 마지막 키 · 마우스 입력(순환 재개 30초)
  qint64 critical_cleared_us_ = -1;  // 미처리 심각 알람이 0 이 된 때
  bool critical_open_ = false;

  ui::AppBar* app_bar_ = nullptr;
  ui::kit::ScreenState* state_ = nullptr;  // 화면 전체(불러오는 중 · 권한 없음 · 서버 준비 중 · 오류)
  // S16-00
  QLabel* pending_n_ = nullptr;
  QLabel* mine_n_ = nullptr;
  QLabel* today_n_ = nullptr;
  SymLabel* live_ = nullptr;
  SymLabel* switching_badge_ = nullptr;
  QLabel* mode_chip_ = nullptr;
  QLabel* rotation_ = nullptr;
  QToolButton* sound_ = nullptr;
  QPushButton* to_live_ = nullptr;
  // 알림 띠
  QFrame* toast_band_ = nullptr;
  SymLabel* toast_label_ = nullptr;
  // S16-01
  QLabel* queue_n_ = nullptr;
  QStackedWidget* queue_stack_ = nullptr;
  QWidget* rows_box_ = nullptr;
  QVBoxLayout* rows_ = nullptr;
  QList<QFrame*> row_widgets_;
  QLabel* queue_empty_today_ = nullptr;
  // S16-02
  QStackedWidget* center_stack_ = nullptr;
  SymLabel* sev_chip_ = nullptr;
  QLabel* title_ = nullptr;
  QLabel* alarm_id_ = nullptr;
  QLabel* meta_ = nullptr;
  QPushButton* ack_ = nullptr;
  QLabel* owner_ = nullptr;
  QPushButton* take_ = nullptr;
  QLabel* mine_chip_ = nullptr;
  QPushButton* replay_ = nullptr;
  SymLabel* replay_sev_ = nullptr;
  QLabel* replay_time_ = nullptr;
  video::VideoWidget* replay_video_ = nullptr;
  QLabel* replay_note_ = nullptr;
  AlarmReplay* replay_player_ = nullptr;
  QWidget* live_stage_ = nullptr;
  video::VideoWidget* video_ = nullptr;
  QLabel* stage_note_ = nullptr;
  QLabel* live_label_ = nullptr;
  SymLabel* rec_badge_ = nullptr;
  QLabel* live_clock_ = nullptr;
  QWidget* nearby_box_ = nullptr;
  QHBoxLayout* nearby_row_ = nullptr;
  QList<QPushButton*> nearby_buttons_;
  QPointer<gridview::LiveHandle> live_handle_;
  QString live_camera_;
  // S16-03
  QLabel* sop_count_ = nullptr;
  QVBoxLayout* sop_rows_ = nullptr;
  QList<SopRow*> sop_boxes_;
  QLabel* sop_none_ = nullptr;
  // S16-04
  QLabel* save_status_ = nullptr;
  QLabel* lock_note_ = nullptr;
  QWidget* process_box_ = nullptr;
  QPlainTextEdit* memo_ = nullptr;
  SymLabel* memo_error_ = nullptr;
  QHBoxLayout* quick_row_ = nullptr;
  QList<QPushButton*> quick_buttons_;
  QFrame* false_confirm_ = nullptr;
  QPushButton* done_ = nullptr;
  QPushButton* false_ = nullptr;
  QPushButton* escalate_ = nullptr;
  QPushButton* next_ = nullptr;
  QFrame* fail_band_ = nullptr;
  QLabel* fail_text_ = nullptr;
  // S16-05
  QPushButton* mon_set_ = nullptr;
  QPushButton* mon_none_ = nullptr;
  MonitorDiagram* mon_diagram_ = nullptr;
  QLabel* mon_label_ = nullptr;
  // S16-06
  QLabel* ho_pending_ = nullptr;
  QLabel* ho_mine_ = nullptr;
  QStackedWidget* ho_stack_ = nullptr;
  QComboBox* ho_to_ = nullptr;
  QPlainTextEdit* ho_memo_ = nullptr;
  QPushButton* ho_ask_ = nullptr;
  SymLabel* ho_confirm_title_ = nullptr;
  QLabel* ho_confirm_text_ = nullptr;
  QPushButton* ho_do_ = nullptr;
  QLabel* ho_error_label_ = nullptr;
  SymLabel* ho_done_label_ = nullptr;
  QFrame* ho_logout_band_ = nullptr;
  SymLabel* ho_logout_text_ = nullptr;

  QTimer* reload_timer_ = nullptr;
  QTimer* tick_timer_ = nullptr;
  QTimer* sound_timer_ = nullptr;
  QTimer* blink_timer_ = nullptr;
};

}  // namespace nvr::client::screens::alarm
