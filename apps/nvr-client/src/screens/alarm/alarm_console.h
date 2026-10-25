#pragma once
// 알람 콘솔(S16) — "창" 의 별도 창(도구 창 "alarm")에 뜨는 화면. objectName S16.
//   S16-00 머리: 대기 n · 내 담당 n · 오늘 처리 n · ● 실시간 수신(끊기면 ○ 수신 중단 n초) · ⟳ 전환 중 · [모두 확인] [라이브로]
//   S16-01 대기열(왼쪽): 심각도 → 오래된 순 · 대기 시간 · 담당자 · ×N 묶음 · ⇧ 상위 보고. [대기열 | 처리 내역] — 처리 내역은 기간 · 결과 · 검색 필터.
//   S16-02 알람 상세(가운데): 심각도 · 유형 · 카메라 · 시각 · 관련 카메라 라이브 미리보기 · [이벤트 재생 · −5초](playback.open)
//   S16-04 처리(오른쪽): [확인](담당) · [가져오기] · 조치 메모(필수) · 조치 완료 · 오경보(확인) · 상위 보고 · 다음 알람
//   S16-05 알람 표시: 소리(확인 안 한 ◆ 심각 알람이 있는 동안 반복) · 깜빡임(확인 안 한 알람 행)
// 확인(alarm.ack) = 담당하기(POST /alarms/{id}/claim) — 확인한 알람은 소리 · 깜빡임을 멈추고 처리할 수 있다.
// 모두 확인(alarm.ack_all) = 확인 안 한 것 모두 담당 — 영향 범위 + 사유 + 2차 확인(DangerConfirm).
// 처리 = POST /alarms/{id}/resolve {memo}(오경보면 result:"false_alarm") · …/escalate {memo}. 조치 메모가 없으면 닫지 않는다.
// 서버에 알람이 없으면(GET /alarms 404 · 405 · 501) 이벤트 대체 모드: 미확인 이벤트를 60초 묶음 알람으로 보이고, 확인은 이 관제석에서만,
// 조치 완료 · 오경보 = 묶음의 이벤트를 모두 POST /events/{id}/ack {memo}, 담당자 · 상위 보고는 서버 준비 중(비활성 + 툴팁).
// 서버 전환 중(재로그인 · 연결 끊김)에 보낸 확인 · 처리는 지우지 않고 모아 두었다가 sessionRestored 뒤 다시 보낸다.
// 그 밖의 저장 실패는 메모를 그대로 두고 띠에 [다시 시도] [버리기].
#include <functional>
#include <map>
#include <optional>

#include <QElapsedTimer>
#include <QList>
#include <QPointer>
#include <QString>
#include <QVariantMap>
#include <QWidget>

#include "screens/alarm/alarm_logic.h"

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDialog;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTimer;
class QVBoxLayout;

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

namespace nvr::client::screens::alarm {

class AlarmConsole : public QWidget {
  Q_OBJECT
 public:
  struct Deps {
    net::RestClient* rest = nullptr;
    net::SessionManager* session = nullptr;  // 내 사용자 이름 · 서버 전환 · SSE. 없으면 user 를 쓴다(시험).
    gridview::ILiveSource* live = nullptr;   // 관련 카메라 미리보기. 없으면 "영상 없음".
    QString user;
    std::function<qint64()> now;  // UTC μs(시험용). 없으면 지금
    int reload_ms = 15000;        // SSE 가 없을 때도 대기열이 늦지 않게 다시 받는 주기
    int sound_ms = 3000;
    int blink_ms = 500;
    QString settings_path;  // 소리 · 깜빡임 설정을 남길 client.ini. 비면 남기지 않는다.
  };
  enum class Mode { Unknown, Alarms, Events };
  enum class Close { Done, FalseAlarm, Escalate };

  explicit AlarmConsole(Deps deps, QWidget* parent = nullptr);
  ~AlarmConsole() override;

  void reload();
  Mode mode() const { return mode_; }
  const QList<Alarm>& queue() const { return queue_; }
  int todayCount() const { return today_; }
  QString selected() const { return selected_; }
  void select(const QString& id);
  // alarm.resolve — alarm_id → event → camera 순으로 찾아 고르고 조치 메모에 포커스. 아직 대기열에 없으면 받은 뒤에.
  void focusAlarm(const QString& alarm_id, const QString& event_id, const QString& camera);
  void selectNext();

  // alarm.ack — 고른 알람 확인(담당)
  void acknowledge();
  // 고른 알람이 다른 사람 담당이면 가져온다(서버가 감사에 남긴다)
  void takeOver();
  // alarm.ack_all — 영향 범위 + 사유 + 2차 확인. 확인할 것이 없으면 nullptr. 창은 닫힐 때 스스로 지워진다.
  QDialog* askAckAll();
  void ackAll(const QString& reason);
  // 조치 메모가 없으면 false(메모 오류 표시). 오경보는 askFalseAlarm 의 확인을 거친 뒤 부른다.
  bool closeSelected(Close how);
  // 오경보 확인("규칙 오경보율에 반영됩니다") — 메모가 없으면 열지 않고 메모 오류
  void askFalseAlarm();

  void setSoundEnabled(bool on);
  bool soundEnabled() const { return sound_on_; }
  void setBlinkEnabled(bool on);
  bool blinkEnabled() const { return blink_on_; }
  // 소리를 내야 하는가 — 소리 켬 · 확인 안 한 ◆ 심각 알람이 있음
  bool soundActive() const;
  // 깜빡여야 하는가 — 깜빡임 켬 · 확인 안 한 알람이 있음
  bool blinking() const;
  int soundCount() const { return sounds_; }

  // 서버 전환 중 — 머리에 "전환 중", 보내는 확인 · 처리는 모아 둔다
  void setSwitching(bool on);
  bool switching() const { return switching_; }
  // 다시 로그인됨 — 모아 둔 것을 보내고 대기열을 다시 받는다
  void onSessionRestored();
  int pendingSends() const { return static_cast<int>(pending_.size()); }
  void handleSse(const net::SseEvent& ev);

  // 처리 내역(이력 필터)
  void showHistory(bool on);
  void searchHistory();
  const QList<Alarm>& history() const { return history_; }

 signals:
  void intentRequested(const QString& id, const QVariantMap& args);
  // 확인 안 한 새 ◆ 심각 알람이 왔다(설치가 창을 앞으로 띄운다)
  void criticalArrived();

 protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;

 private:
  struct Send {
    enum class Kind { Claim, Done, FalseAlarm, Escalate } kind;
    Alarm alarm;
    QString memo;
  };

  QWidget* buildHead();
  QWidget* buildQueue();
  QWidget* buildDetail();
  QWidget* buildSide();
  QWidget* buildHistory();

  qint64 now() const;
  QString me() const;
  QString cameraName(const QString& id) const;
  Alarm* find(const QString& id);
  const Alarm* current() const;
  bool canProcess(const Alarm& a) const;

  void loadCameras();
  void loadQueue();
  void loadToday();
  void applyQueue(QList<Alarm> alarms);
  void upsert(const Alarm& a);
  void rebuildRows();
  void refreshHead();
  void refreshDetail();
  void refreshSide();
  void refreshBlink();
  void tickSound();
  void applyPendingFocus();

  void send(Send s);
  void finish(const Send& s);
  void failed(const Send& s, const net::ApiResult& r);
  void setSaveState(const QString& state, const QString& text);
  void flushPending();

  void openLive();
  void closeLive();
  void saveSettings() const;

  Deps deps_;
  Mode mode_ = Mode::Unknown;
  QList<Alarm> queue_;
  QList<Alarm> history_;
  std::map<QString, QString> camera_names_;
  std::map<QString, QString> memos_;  // 알람 id → 쓰다 만 조치 메모(고르는 알람이 바뀌어도 남긴다)
  QString selected_;
  struct Focus {
    QString alarm, event, camera;
  };
  std::optional<Focus> pending_focus_;
  QList<Send> pending_;          // 서버 전환 중이라 못 보낸 것(다시 로그인되면 보낸다)
  std::optional<Send> fail_;     // 마지막 저장 실패(다시 시도 · 버리기)
  int busy_ = 0;
  int today_ = 0;
  int sounds_ = 0;
  int generation_ = 0;
  bool loading_ = false;
  bool sound_on_ = true, blink_on_ = true;
  bool blink_phase_ = false;
  bool switching_ = false;
  bool receiving_ = true;
  bool false_ask_ = false;
  QElapsedTimer stalled_;

  ui::kit::ScreenState* state_ = nullptr;  // 화면 전체(권한 없음 · 서버 준비 중 · 오류)
  QLabel* pending_n_ = nullptr;
  QLabel* mine_n_ = nullptr;
  QLabel* today_n_ = nullptr;
  QLabel* live_ = nullptr;
  QLabel* switching_badge_ = nullptr;
  QLabel* mode_chip_ = nullptr;
  QPushButton* ack_all_ = nullptr;
  QPushButton* to_live_ = nullptr;

  QStackedWidget* left_stack_ = nullptr;
  QPushButton* tab_queue_ = nullptr;
  QPushButton* tab_history_ = nullptr;
  QLabel* queue_n_ = nullptr;
  ui::kit::ScreenState* queue_state_ = nullptr;
  QWidget* rows_box_ = nullptr;
  QVBoxLayout* rows_ = nullptr;
  QList<QFrame*> row_widgets_;

  QComboBox* hist_range_ = nullptr;
  QComboBox* hist_state_ = nullptr;
  QLineEdit* hist_text_ = nullptr;
  ui::kit::ScreenState* hist_view_ = nullptr;
  QListWidget* hist_list_ = nullptr;
  QLabel* hist_count_ = nullptr;

  QStackedWidget* detail_stack_ = nullptr;
  QLabel* sev_chip_ = nullptr;
  QLabel* title_ = nullptr;
  QLabel* alarm_id_ = nullptr;
  QLabel* meta_ = nullptr;
  QLabel* owner_ = nullptr;
  QWidget* stage_ = nullptr;
  video::VideoWidget* video_ = nullptr;
  QLabel* stage_note_ = nullptr;
  QLabel* live_label_ = nullptr;
  QPushButton* replay_ = nullptr;
  QPointer<gridview::LiveHandle> live_handle_;
  QString live_camera_;

  QPushButton* ack_ = nullptr;
  QPushButton* take_ = nullptr;
  QLabel* lock_note_ = nullptr;
  QPlainTextEdit* memo_ = nullptr;
  QLabel* memo_error_ = nullptr;
  QFrame* false_confirm_ = nullptr;
  QPushButton* done_ = nullptr;
  QPushButton* false_ = nullptr;
  QPushButton* escalate_ = nullptr;
  QPushButton* next_ = nullptr;
  QLabel* save_status_ = nullptr;
  QFrame* fail_band_ = nullptr;
  QLabel* fail_text_ = nullptr;
  QCheckBox* sound_ = nullptr;
  QCheckBox* blink_ = nullptr;

  QTimer* reload_timer_ = nullptr;
  QTimer* tick_timer_ = nullptr;
  QTimer* sound_timer_ = nullptr;
  QTimer* blink_timer_ = nullptr;
};

}  // namespace nvr::client::screens::alarm
