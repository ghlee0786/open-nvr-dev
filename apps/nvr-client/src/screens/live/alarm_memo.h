#pragma once
// 알람 조치 메모 창(S1-19) — 실시간 이벤트 패널에서 알람에 연결된 이벤트의 [확인]이 연다(캔버스 Main.dc.html memo*).
//   ◆ 알람 조치 · ? · ✕ / 시각 · 유형 · 카메라 / 결과(조치 완료 · 오경보 · 인계) / 조치 메모(필수)
//   / [알람 콘솔에서 열기] … [취소] [확인 기록]
// [확인 기록] — 메모가 비면 보내지 않고 "✕ 조치 메모를 입력해야 기록할 수 있습니다". 결과마다(PRD R15 · R12.5):
//   조치 완료 = POST /api/v1/alarms/{id}/resolve {memo} · 오경보 = 같은 곳 {memo, result:"false_alarm"}
//   · 인계 = POST /api/v1/handovers {memo, alarm_ids:[id]}.
//   알람 API 가 아직 없으면(404 · 405 · 501) 조치 완료 · 오경보는 이벤트 확인 POST /api/v1/events/{event}/ack {memo} 로 남긴다
//   (S16 의 이벤트 대체 모드와 같은 기록). 인계는 대체가 없어 "서버 준비 중" 을 보이고 창을 둔다.
//   실패하면 메모를 지우지 않고 창 안에 원인 + 다시 시도. 성공하면 recorded 를 내고 닫는다.
// [알람 콘솔에서 열기] = consoleRequested(조립이 alarm.resolve 의도로 S16 을 연다) 뒤 닫는다. [취소] · ✕ · Esc = 닫기.
// 서버 전환 중(setSwitching)에는 [확인 기록]을 막고 "서버 전환 중 — 전환 뒤 기록" 을 보인다.
// objectName: 창 "S1-19" · 결과 "S1-19-result-done|false|handover" · 메모 "S1-19-memo" · 오류 "S1-19-error"
//   · [알람 콘솔에서 열기] "S1-19-console" · [취소] "S1-19-cancel" · ✕ "S1-19-close" · [확인 기록] "S1-19-done".
#include <QDialog>
#include <QString>

#include "screens/live/event_panel.h"

class QButtonGroup;
class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace nvr::client::net {
class RestClient;
}

namespace nvr::client::screens::live {

class AlarmMemoDialog : public QDialog {
  Q_OBJECT
 public:
  AlarmMemoDialog(net::RestClient* rest, const LiveEvent& ev, const QString& camera_name, QWidget* parent = nullptr);

  const LiveEvent& event() const { return ev_; }
  // "done" · "false" · "handover"
  QString result() const;
  void setResult(const QString& result);
  void setMemo(const QString& memo);
  void setSwitching(bool switching);
  // 마지막으로 보인 오류(없으면 빈 값)
  QString errorText() const;
  bool busy() const { return busy_; }

 public slots:
  void submit();

 signals:
  // 서버에 기록됐다(result = done · false · handover)
  void recorded(const QString& event_id, const QString& result);
  void consoleRequested(const nvr::client::screens::live::LiveEvent& ev);

 private:
  void send(const QString& path, const nlohmann::json& body, bool fallback);
  void fail(const QString& text);
  void finish();
  void refreshButtons();

  net::RestClient* rest_;
  LiveEvent ev_;
  QButtonGroup* results_;
  QPlainTextEdit* memo_;
  QLabel* error_;
  QLabel* error_icon_;
  QWidget* error_row_;
  QPushButton* done_;
  bool busy_ = false, switching_ = false;
};

}  // namespace nvr::client::screens::live
