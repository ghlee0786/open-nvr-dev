#include <QAction>
#include <QDockWidget>

#include "actions/action_registry.h"
#include "net/session_manager.h"
#include "screens/camera_tree/camera_tree.h"
#include "screens/installers.h"
#include "screens/screen_host.h"

namespace nvr::client::screens {

void installCameraTree(const ScreenContext& ctx) {
  auto* tree = new camera_tree::CameraTree(ctx.rest);
  ScreenHost* host = ctx.host;
  tree->setIntentHandler([host](const QString& id, const QVariantMap& args) { host->invoke(id, args); });
  QDockWidget* dock = host->addLeftDock(QStringLiteral("cameraTree"), QStringLiteral("카메라"), tree);

  QObject::connect(ctx.session, &net::SessionManager::sseEvent, tree, &camera_tree::CameraTree::handleSse);
  // 다른 노드로 옮겼거나 다시 로그인했으면 목록 · 상태를 새로 읽는다
  QObject::connect(ctx.session, &net::SessionManager::sessionRestored, tree, &camera_tree::CameraTree::reload);
  QObject::connect(ctx.session, &net::SessionManager::loggedIn, tree, &camera_tree::CameraTree::reload);
  if (QAction* a = ctx.actions->action(QStringLiteral("tree.search")))
    QObject::connect(a, &QAction::triggered, tree, [dock, tree] {
      dock->show();
      dock->raise();
      tree->focusSearch();
    });
  tree->reload();
}

}  // namespace nvr::client::screens
