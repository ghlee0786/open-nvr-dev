#pragma once
// 메인 창 셸(계약 5) — AppBar(메뉴 위젯) · 왼쪽/오른쪽 도크 · 작업 공간별 중앙 화면 · 상태 표시줄.
// 화면 내용(S0–S23)은 다른 카드가 setWorkspaceWidget 과 도크 setWidget 으로 넣는다.
#include <map>

#include <QMainWindow>

#include "common/workspace.h"

class QDockWidget;
class QStackedWidget;

namespace nvr::client::ui {

class AppBar;

class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  explicit MainWindow(QWidget* parent = nullptr);

  AppBar* appBar() const { return app_bar_; }
  // objectName "dockLeft", 제목 "카메라"
  QDockWidget* leftDock() const { return left_; }
  // objectName "dockRight"
  QDockWidget* rightDock() const { return right_; }
  // 작업 공간의 중앙 위젯을 넣는다(창이 소유). 넣기 전에는 '준비 중' 자리 표시가 보인다.
  void setWorkspaceWidget(Workspace w, QWidget* widget);
  void setWorkspace(Workspace w);
  Workspace workspace() const { return workspace_; }
  void showNotice(const QString& text, int ms = 5000);
  void addStatusWidget(QWidget* widget);

 signals:
  void workspaceChanged(nvr::client::Workspace w);

 private:
  AppBar* app_bar_ = nullptr;
  QDockWidget* left_ = nullptr;
  QDockWidget* right_ = nullptr;
  QStackedWidget* stack_ = nullptr;
  std::map<Workspace, QWidget*> pages_;
  Workspace workspace_ = Workspace::Live;
};

}  // namespace nvr::client::ui
