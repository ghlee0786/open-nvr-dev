#pragma once
// 탭 오른쪽 클릭 메뉴 · 창 배치 화면이 함께 쓰는 동작(ActionRegistry 에 등록, 메뉴는 동작 id 로 붙인다).
//   window.detach.new      새 창으로 분리(메인 창과 같은 모니터)         Ctrl+Shift+N
//   window.send.1 … 4      모니터 N 으로 보내기(번호 = 창 배치 화면의 번호)
//   window.send.fullscreen 보낸 뒤 전체 화면(켜고 끄기, 이 PC 의 client.ini 에 기억)
//   monitors.arrange       창 배치 화면 열기                              Ctrl+Shift+W
// 대상 탭: QAction::data() 에 탭 id 가 있으면 그 탭(메뉴가 띄우기 전에 넣는다 — 한 번 쓰면 비운다), 없으면 활성 탭.
// window.send.N 의 동적 속성 connected(bool) · monitorName(QString) 은 모니터가 바뀔 때마다 다시 적는다 —
// 메뉴는 connected 가 거짓이면 흐리게 보이고 "연결 안 됨" 을 붙인다(누르면 알림만 낸다).
// 알람 모니터(S3-05) — 관제석(이 PC)마다 한 대. client.ini 의 monitors/alarm_monitor 에 ScreenRef JSON(시리얼 · 이름 · 좌표)으로
// 기억한다 — 연결 순서가 바뀌어도 같은 모니터를 찾는다. 지정한 모니터가 연결되지 않았거나 지정이 없으면 알람은 주 창 팝업(S16).
#include <optional>

#include <QObject>
#include <QString>

#include "monitors/screen_ref.h"
#include "screens/screen_context.h"

class QAction;

namespace nvr::client::screens::multimonitor {

constexpr int kSendSlots = 4;
QString sendActionId(int number);
inline const QString kDetachNewId = QStringLiteral("window.detach.new");
inline const QString kSendFullscreenId = QStringLiteral("window.send.fullscreen");
inline const QString kArrangeId = QStringLiteral("monitors.arrange");

// 이 PC 의 알람 모니터(없으면 nullopt) — 알람 콘솔이 알람 화면을 띄울 모니터를 고를 때 읽는다
std::optional<monitors::ScreenRef> loadAlarmMonitor();

class WindowActions : public QObject {
  Q_OBJECT
 public:
  WindowActions(const ScreenContext& ctx, QObject* parent = nullptr);

  bool sendFullscreen() const;
  void setSendFullscreen(bool on);
  // 탭을 모니터 number(창 배치 화면의 번호)로 보낸다. 연결 안 된 모니터면 알림만.
  void send(const QString& tab, int number);
  void detachNew(const QString& tab);
  // window.send.N 의 connected · monitorName 다시 적기
  void refresh();

  // 알람 모니터 — 지정하면 앞 지정은 풀린다(한 대만). nullopt = 지정 없음.
  std::optional<monitors::ScreenRef> alarmMonitor() const { return alarm_; }
  void setAlarmMonitor(const std::optional<monitors::ScreenRef>& ref);

 signals:
  void sendFullscreenChanged(bool on);
  void alarmMonitorChanged();

 private:
  QString targetTab(QAction* action) const;

  ScreenContext ctx_;
  QAction* fullscreen_ = nullptr;
  std::optional<monitors::ScreenRef> alarm_;
};

}  // namespace nvr::client::screens::multimonitor
