#pragma once
// 메인 창 셸(계약 5) — AppBar(메뉴 위젯) · 왼쪽/오른쪽 도크 · 작업 공간별 중앙 화면 + 하단 패널 · 상태 표시줄.
// 설정 작업 공간 = 왼쪽 목록(묶음별) + 오른쪽 페이지(처음 열 때 만든다). "창" 메뉴의 별도 창(도구 창)도 여기서 띄운다.
// 화면 내용은 화면 카드가 screens::ScreenHost 를 거쳐 넣는다 — 넣지 않은 작업 공간은 '준비 중' 자리 표시가 보인다.
#include <functional>
#include <map>
#include <vector>

#include <QList>
#include <QMainWindow>
#include <QPointer>
#include <QString>
#include <QStringList>

#include "common/workspace.h"

class QDockWidget;
class QHBoxLayout;
class QLabel;
class QToolButton;
class QListWidget;
class QSplitter;
class QStackedWidget;

namespace nvr::client::ui {

class AppBar;

class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  using Factory = std::function<QWidget*()>;

  explicit MainWindow(QWidget* parent = nullptr);

  AppBar* appBar() const { return app_bar_; }
  // objectName "dockLeft", 제목 "카메라" — 화면이 addDock 으로 왼쪽 도크를 넣으면 숨는다
  QDockWidget* leftDock() const { return left_; }
  // objectName "dockRight" — 화면이 addDock 으로 오른쪽 도크를 넣으면 숨는다
  QDockWidget* rightDock() const { return right_; }
  // 작업 공간의 중앙 위젯을 넣는다(창이 소유). 넣기 전에는 '준비 중' 자리 표시가 보인다.
  void setWorkspaceWidget(Workspace w, QWidget* widget);
  void setWorkspace(Workspace w);
  Workspace workspace() const { return workspace_; }
  void showNotice(const QString& text, int ms = 5000);
  // 상태 표시줄에 더한다(캔버스 Main 아래 줄): 왼쪽부터 항목들 → ? 설명(위로 연다) → 알림(showNotice) → … →
  // 오른쪽 끝 [시스템 상태](도구 창 "health" 가 있을 때) · 현재 시각(statusClock). 항목은 ? 앞에 더한 차례로 선다.
  void addStatusWidget(QWidget* widget);

  // 도크(objectName = id)를 area 에 더한다. 같은 area 의 도크끼리는 탭으로 겹친다. 이미 있는 id 면 그 도크의 내용을 바꾼다.
  QDockWidget* addDock(Qt::DockWidgetArea area, const QString& id, const QString& title, QWidget* widget);
  // 작업 공간의 중앙 아래 패널(타임라인 등). 그 작업 공간일 때만 보인다. 다시 부르면 바꾼다.
  void setBottomPanel(Workspace w, QWidget* widget);
  QWidget* bottomPanel(Workspace w) const;

  // 설정 페이지 등록 — factory 는 처음 열 때 한 번 부른다. 목록은 group 의 첫 등록 순서 → 그 안의 등록 순서.
  void addSettingsPage(const QString& page_id, const QString& title, const QString& group, Factory factory);
  // 설정 작업 공간으로 가서 그 페이지를 연다. 모르는 id 면 false(작업 공간만 바뀐다).
  bool openSettingsPage(const QString& page_id);
  // 만들어졌으면 그 위젯, 아니면 nullptr
  QWidget* settingsPage(const QString& page_id) const;
  // 설정 목록에서 뺀다(만든 페이지도 지운다). 열려 있던 페이지면 설정 작업 공간의 빈 자리로. 없으면 아무 일 없음.
  void removeSettingsPage(const QString& page_id);
  QString currentSettingsPage() const { return current_settings_; }
  QStringList settingsPageIds() const;

  // 별도 창(objectName = id) — factory 는 처음 열 때 한 번 부른다. 닫으면 숨기만 하고 다시 열면 그대로 보인다.
  void addToolWindow(const QString& id, const QString& title, Factory factory);
  // 띄워 앞으로 가져온다. 모르는 id 면 nullptr.
  QWidget* openToolWindow(const QString& id);
  QWidget* toolWindow(const QString& id) const;
  // 로그아웃(spare 16) — 만든 설정 페이지 · 도구 창을 모두 버린다(목록 · 메뉴 자리는 그대로). 다음에 열 때 공장으로 새로 만들어
  // 그때 사용자의 권한으로 읽는다 — 앞 사용자의 목록 · 결과가 남지 않게. 작업 공간 페이지는 공장이 없어 대상이 아니다.
  void dropBuiltPages();
  //   리뷰 F1: 페이지가 띄운 모달(QMessageBox · QFileDialog · QInputDialog …) 고리 안에서 불리면 페이지를 그 자리에서 지우지 않는다 —
  //   즉시 숨기고 · 끄고 · 열린 모달을 닫은 뒤, 실제 삭제는 이벤트 고리가 기준 단계로 돌아오고 모달이 없을 때까지 미룬다.

 signals:
  void workspaceChanged(nvr::client::Workspace w);
  void settingsPageOpened(const QString& page_id);

 private:
  // 로그아웃으로 버린 페이지 · 도구 창을 안전한 때(기준 고리 · 모달 없음)에 지운다
  void purgeDropped();
  QList<QPointer<QWidget>> dropped_;
  int base_loop_level_ = -1;  // 주 이벤트 고리의 단계(처음 도는 0 타이머에서 잰다)
  struct SettingsPage {
    QString id, title, group;
    Factory factory;
    QWidget* widget = nullptr;
  };
  struct ToolWindow {
    QString title;
    Factory factory;
    QWidget* window = nullptr;
  };
  void ensureSettingsWorkspace();
  void rebuildSettingsNav();
  void showBottomPanel();
  void buildStatusBar();
  // F6 구역(차례대로): AppBar · 왼쪽 도크들 · 중앙 · 오른쪽 도크들 · 상태 표시줄
  QList<QWidget*> focusRegions() const;
  void cycleRegion(int step);

  AppBar* app_bar_ = nullptr;
  QDockWidget* left_ = nullptr;
  QDockWidget* right_ = nullptr;
  QSplitter* split_ = nullptr;
  QStackedWidget* stack_ = nullptr;
  QStackedWidget* bottom_ = nullptr;
  std::map<Workspace, QWidget*> pages_;
  std::map<Workspace, QWidget*> bottoms_;
  Workspace workspace_ = Workspace::Live;
  std::vector<SettingsPage> settings_;
  QListWidget* settings_nav_ = nullptr;
  QStackedWidget* settings_stack_ = nullptr;
  QString current_settings_;
  std::map<QString, ToolWindow> tools_;
  QWidget* status_tail_ = nullptr;  // 상태 표시줄 한 줄 전체(항목 · ? · 알림 · [시스템 상태] · 현재 시각)
  QHBoxLayout* status_items_ = nullptr;  // addStatusWidget 항목이 들어가는 자리(? 앞)
  QLabel* notice_ = nullptr;             // showNotice 글(statusNotice)
  QToolButton* health_link_ = nullptr;
  QLabel* clock_ = nullptr;
};

}  // namespace nvr::client::ui
