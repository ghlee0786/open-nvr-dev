#pragma once
// 창 배치 화면(S3) — monitors.arrange · Ctrl+Shift+W 가 주 창 위(AppBar 아래 전체)에 덮어 연다.
//   머리: 모니터 n/m 연결 · 창 n · 저장 상태 · [식별] [기억 지우기] [닫기]
//   왼쪽: 모니터 배치도(창 상자를 끌어 다른 모니터로) · 창 목록(이번 실행 결과)
//   오른쪽: 고른 모니터 정보 · 역할(일반 / 알람 모니터, S3-05) · 탭 메뉴(활성 탭에 대한 탭 오른쪽 클릭 메뉴와 같은 동작)
// 화면은 WindowManager 의 지금 상태를 그대로 보일 뿐 따로 기억하지 않는다 — 창이 바뀌면(windowsChanged) 다시 그린다.
// 캔버스(MultiMonitor.dc.html) 핸들러 대응: m.pick = selectMonitor · pickMon3 = [자세히] · setNormal / setAlarm = 역할 ·
// toggleIdentify = [식별] · toggleFull = 보낸 뒤 전체 화면 · askForget / cancelForget / doForget = 기억 지우기 확인 줄.
// property("screenState") = ready | empty(분리 창 없음) | error(모니터 목록 없음) — E2E 드라이버가 본다.
#include <vector>

#include <QPointer>
#include <QString>
#include <QTimer>
#include <QWidget>

#include "screens/multimonitor/arrange_logic.h"
#include "screens/screen_context.h"

class QLabel;
class QPushButton;
class QStandardItemModel;
class QVBoxLayout;

namespace nvr::client::ui::kit {
class DataTable;
}

namespace nvr::client::screens::multimonitor {

class MonitorMap;
class WindowActions;

class ArrangeScreen : public QWidget {
  Q_OBJECT
 public:
  static constexpr int kSaveWarnMs = 3000;  // 이만큼 올라가지 않으면 "저장 안 됨"

  // parent = 덮을 위젯(보통 ScreenHost::overlayParent())
  ArrangeScreen(const ScreenContext& ctx, WindowActions* actions, QWidget* parent);

  void open();
  void close();
  MonitorMap* map() const { return map_; }
  QStandardItemModel* rows() const { return rows_; }
  const std::vector<MonitorItem>& monitors() const { return items_; }
  void selectMonitor(int number);
  void setIdentify(bool on);
  // [기억 지우기] — 확인 줄을 보인다(창이 없으면 아무것도 하지 않는다)
  void requestForget();
  // 역할(S3-05) — 고른 모니터를 알람 모니터로(한 대만) · 일반으로(고른 모니터가 알람 모니터일 때만 지정을 푼다)
  void setAlarmRole(bool alarm);
  // 알람 모니터 번호(지정 없으면 0)
  int alarmNumber() const { return alarm_number_; }
  void refresh();

 signals:
  void closed();

 protected:
  bool event(QEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  QWidget* buildHeader();
  QWidget* buildLeft();
  QWidget* buildSide();
  void refreshDetail();
  void refreshMenu();
  void refreshSave();
  void refreshIdentifyWindows();
  void refreshRole();
  void fit();
  int mainScreen() const;
  QString tabName(const std::string& id) const;

  ScreenContext ctx_;
  WindowActions* actions_;
  std::vector<MonitorItem> items_;
  std::vector<QString> box_windows_;  // items_ 순서 — 오른쪽 정보의 "창" 줄
  bool forgot_ = false, save_warn_ = false;
  bool merging_ = false, merged_ = false;  // 409 병합 뒤 다음 저장 = "다른 PC 의 변경을 합침"
  QString saved_at_;
  int alarm_number_ = 0;
  int menu_current_ = 0;  // 활성 탭이 지금 떠 있는 모니터 번호 — 탭 메뉴에서 뺀다
  QTimer save_timer_;
  std::vector<QPointer<QWidget>> identify_windows_;

  QLabel* monitors_chip_ = nullptr;
  QLabel* windows_chip_ = nullptr;
  QLabel* save_ = nullptr;
  QPushButton* save_retry_ = nullptr;
  QPushButton* identify_ = nullptr;
  QPushButton* role_normal_ = nullptr;
  QPushButton* role_alarm_ = nullptr;
  QLabel* role_fallback_ = nullptr;
  QWidget* empty_ = nullptr;
  QPushButton* forget_ = nullptr;
  QWidget* confirm_ = nullptr;
  QLabel* confirm_text_ = nullptr;
  QWidget* moved_ = nullptr;
  QLabel* moved_text_ = nullptr;
  QLabel* moved_detail_ = nullptr;
  int moved_monitor_ = 0;
  MonitorMap* map_ = nullptr;
  ui::kit::DataTable* table_ = nullptr;
  QStandardItemModel* rows_ = nullptr;
  QLabel* detail_title_ = nullptr;
  QLabel* detail_name_ = nullptr;
  QLabel* detail_state_ = nullptr;
  QLabel* detail_serial_ = nullptr;
  QLabel* detail_res_ = nullptr;
  QLabel* detail_windows_ = nullptr;
  QLabel* menu_title_ = nullptr;
  QVBoxLayout* send_box_ = nullptr;
  std::vector<QPushButton*> send_buttons_;
  QPushButton* fullscreen_ = nullptr;
  QPushButton* rotation_ = nullptr;
};

}  // namespace nvr::client::screens::multimonitor
