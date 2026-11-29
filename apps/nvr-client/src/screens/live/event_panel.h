#pragma once
// 실시간 이벤트 패널 — 새 것이 위. 행 = 심각도 막대 · 시각 · 심각도 기호 + 유형 · [알람] · 카메라 · [확인].
//   처음과 15초마다 GET /api/v1/events(최근 24시간) 로 채우고, SSE event 가 오면 바로 위에 더한다.
//   [확인] = POST /api/v1/events/{id}/ack. 알람에 연결된 이벤트(data.alarm_id)는 조치 메모가 필요하므로
//   alarmResolveRequested 로 넘긴다. 행을 누르면 playRequested(그 시점 재생). 수신이 끊기면 머리에 "수신 중단 n초".
// 행 표기(캔버스 evDefs): 심각도 막대 · 기호 아이콘(◆ diamond-fill · ▲ triangle-fill · ● record-fill) · 유형은 심각도 색 그대로 둔다.
//   이 화면에서 확인하면 [확인] 자리에 "확인됨"(알람이면 "조치 기록"). 서버에서 이미 확인된 채 온 알람은 ✓ 처리됨(정상 색).
//   조작 잠금(setLocked) 동안에는 [확인] 대신 "잠김"(T13 · S1-18 — 영상 · 이벤트는 그대로, 확인만 막는다).
// objectName: 패널 "S1-14" · 미확인 칩 "S1-14-unacked" · 수신 중단 "S1-14-stall"(닫기 단추는 캔버스에 없다 — 접기는 Ctrl+E)
//   · 행 "S1-14-row-<n>"(0 = 맨 위) · 그 행의 [확인] "S1-14-ack-<n>" · 유형 "S1-14-type-<n>" · 표시 글(확인됨 · 조치 기록 · 잠김)
//   "S1-14-note-<n>" · 내용 상태 틀 "S1-14-state".
#include <functional>
#include <optional>

#include <QElapsedTimer>
#include <QList>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QWidget>
#include <nlohmann/json.hpp>

class QLabel;
class QVBoxLayout;

namespace nvr::client::net {
class RestClient;
}
namespace nvr::client::ui::kit {
class ScreenState;
}

namespace nvr::client::screens::live {

struct LiveEvent {
  QString id, camera, type;
  QString alarm;  // 연결된 알람 id(없으면 빈 값)
  int severity = 0;
  qint64 at_us = 0;
  bool acked = false;
};

// REST 목록 항목 · SSE event 의 data 둘 다(camera_id · type · start_us · severity · acked_us · data.alarm_id).
// id · camera 가 없으면 nullopt.
std::optional<LiveEvent> liveEventFromJson(const nlohmann::json& j);
// 서버 유형 id → 화면 이름(모르면 그대로)
QString eventTypeName(const QString& type);

class EventPanel : public QWidget {
  Q_OBJECT
 public:
  static constexpr int kMaxRows = 100;
  // 목록 밖으로 밀려난 미확인 id 를 기억하는 상한(t183 MINOR) — 넘으면 가장 오래된 것부터 버리고 그 카메라는 reload 까지 T3 유지
  static constexpr int kMaxPushedUnacked = 10000;
  static constexpr int kReloadMs = 15000;

  explicit EventPanel(net::RestClient* rest, QWidget* parent = nullptr);

  void setCameraNames(std::function<QString(const QString&)> name);
  // SSE 로 받은 이벤트(같은 id 면 바꾼다)
  void addEvent(const LiveEvent& ev);
  // 알람 상태(SSE alarm · GET /api/v1/alarms 의 id · state). 순환 멈춤은 연결된 알람이 닫혔는지로 본다(결정 L).
  void setAlarmState(const QString& alarm, const QString& state);
  // false 면 그때부터 "수신 중단 n초"
  void setReceiving(bool receiving);
  bool receiving() const { return receiving_; }

  const QList<LiveEvent>& events() const { return events_; }
  int unackedCount() const;
  void setPushedUnackedLimit(int limit) { pushed_limit_ = limit; }  // 시험용(1만 개를 넣지 않고 상한을 본다)
  // 확인하지 않은 심각(critical) 이벤트가 있는가
  bool criticalPending() const;
  ui::kit::ScreenState* state() const { return state_; }

 public slots:
  void reload();
  // 목록 · 확인 기록 · 알람 상태를 비운다(로그아웃 — 다음 사용자에게 남기지 않는다)
  void clear();
  // 행의 [확인]과 같다
  void acknowledge(const QString& id);
  // 다른 곳(S1-19 메모 창)에서 기록이 끝난 이벤트를 이 화면에서 확인한 것으로 둔다
  void markAcked(const QString& id);
  // 다른 운영자가 확인했다(서버 SSE event_acked) — 목록에 확인 표시 · T3 해제 판정은 같고, 이 화면에서 확인한 것으로는 두지 않는다
  void markAckedElsewhere(const QString& id);
  // 조작 잠금 — [확인] 대신 "잠김"
  void setLocked(bool locked);

 public:
  bool locked() const { return locked_; }

 signals:
  void playRequested(const QString& camera, qint64 at_us);
  void alarmResolveRequested(const nvr::client::screens::live::LiveEvent& ev);
  void criticalPendingChanged(bool pending);
  void notice(const QString& text);
  // 그 카메라의 미확인 이벤트를 다 확인했다(정보 = 확인 기록, 알람 연결 = 조치 메모 기록 뒤) — 타일의 이벤트 표시 해제(디자인 T3)
  void cameraEventsAcked(const QString& camera);

 private:
  void rebuild();
  void updateHeader();
  QWidget* makeRow(const LiveEvent& ev, int index);

  net::RestClient* rest_;
  std::function<QString(const QString&)> name_;
  QList<LiveEvent> events_;
  ui::kit::ScreenState* state_;
  QWidget* list_;
  QVBoxLayout* rows_;
  QLabel* unacked_;
  QLabel* stall_;
  QTimer reload_timer_, stall_timer_;
  QElapsedTimer stalled_;
  bool receiving_ = true;
  bool critical_pending_ = false;
  bool loading_ = false;
  bool locked_ = false;
  // 연결된 알람의 상태 — 아는 것만(true = 닫힘). 모르면 이벤트 확인으로 본다.
  QHash<QString, bool> alarm_closed_;
  bool alarms_known_ = false;  // GET /api/v1/alarms 로 열린 목록을 받았다(목록에 없는 알람 = 닫힘)
  void loadAlarms();
  void refreshCritical();
  void applyAck(const QString& id);
  QSet<QString> acked_here_;  // 이 화면에서 확인한 이벤트(다시 받아도 "확인됨" 을 남긴다)
  // 목록 상한(kMaxRows) 밖으로 밀려난 미확인 — 이벤트 id → 카메라. 그 카메라의 T3 해제 판정에 같이 센다(U-046 MINOR 477 · 478)
  QHash<QString, QString> pushed_unacked_;
  QStringList pushed_order_;         // 밀려난 순서(오래된 것 먼저)
  QSet<QString> pushed_overflow_;    // 상한으로 버린 미확인이 있는 카메라 — reload 까지 T3 해제 안 함
  int pushed_limit_ = kMaxPushedUnacked;
};

}  // namespace nvr::client::screens::live

Q_DECLARE_METATYPE(nvr::client::screens::live::LiveEvent)
