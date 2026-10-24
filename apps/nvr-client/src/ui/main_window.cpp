#include "ui/main_window.h"

#include <QDockWidget>
#include <QLabel>
#include <QStackedWidget>
#include <QStatusBar>

#include "common/product.h"
#include "ui/app_bar.h"

namespace nvr::client::ui {

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
  setWindowTitle(QString::fromUtf8(kProductName));
  app_bar_ = new AppBar(this);
  setMenuWidget(app_bar_);
  connect(app_bar_, &AppBar::workspaceRequested, this, &MainWindow::setWorkspace);

  left_ = new QDockWidget(QStringLiteral("카메라"), this);
  left_->setObjectName(QStringLiteral("dockLeft"));
  addDockWidget(Qt::LeftDockWidgetArea, left_);
  right_ = new QDockWidget(QStringLiteral("이벤트"), this);
  right_->setObjectName(QStringLiteral("dockRight"));
  addDockWidget(Qt::RightDockWidgetArea, right_);

  stack_ = new QStackedWidget(this);
  stack_->setObjectName(QStringLiteral("workspaceStack"));
  setCentralWidget(stack_);
  for (Workspace w : {Workspace::Live, Workspace::Playback, Workspace::Events, Workspace::Settings,
                      Workspace::Diagnostics}) {
    auto* placeholder = new QLabel(workspaceName(w) + QStringLiteral(" — 준비 중"), stack_);
    placeholder->setObjectName(QStringLiteral("placeholder_") + workspaceId(w));
    placeholder->setAlignment(Qt::AlignCenter);
    pages_[w] = placeholder;
    stack_->addWidget(placeholder);
  }
  stack_->setCurrentWidget(pages_[workspace_]);
  app_bar_->setWorkspace(workspace_);
  statusBar();  // 상태 표시줄을 처음부터 보이게 만든다
}

void MainWindow::setWorkspaceWidget(Workspace w, QWidget* widget) {
  QWidget* old = pages_[w];
  if (old == widget) return;
  stack_->insertWidget(stack_->indexOf(old), widget);
  pages_[w] = widget;
  if (w == workspace_) stack_->setCurrentWidget(widget);
  stack_->removeWidget(old);
  old->deleteLater();
}

void MainWindow::setWorkspace(Workspace w) {
  app_bar_->setWorkspace(w);
  if (w == workspace_) return;
  workspace_ = w;
  stack_->setCurrentWidget(pages_[w]);
  emit workspaceChanged(w);
}

void MainWindow::showNotice(const QString& text, int ms) { statusBar()->showMessage(text, ms); }

void MainWindow::addStatusWidget(QWidget* widget) { statusBar()->addPermanentWidget(widget); }

}  // namespace nvr::client::ui
