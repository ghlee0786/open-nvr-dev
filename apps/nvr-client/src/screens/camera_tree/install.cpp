#include <QAction>
#include <QDockWidget>

#include "actions/action_registry.h"
#include "net/session_manager.h"
#include "screens/camera_tree/camera_tree.h"
#include "screens/installers.h"
#include "screens/screen_host.h"

namespace nvr::client::screens {

// 왼쪽 도크 "cameraTree"(S1-08) · 의도 'camera.locate {camera}' · 기본 동작 tree.search(Ctrl+Shift+F) = 검색 칸.
// 세션: 로그인 · 전환 끝 = 다시 읽기, 전환 중(Reconnecting) = 서버 전환 중 띠, SSE = 상태 반영.
void installCameraTree(const ScreenContext& ctx) {
  if (!ctx.host) return;
  using camera_tree::CameraTree;
  ScreenHost* host = ctx.host;
  auto* tree = new CameraTree({ctx.rest, ctx.session});
  tree->setIntentHandler([host](const QString& id, const QVariantMap& args) { host->invoke(id, args); });
  QDockWidget* dock = host->addLeftDock(QStringLiteral("cameraTree"), QStringLiteral("카메라"), tree);
  auto show = [dock] {
    if (!dock) return;
    dock->show();
    dock->raise();
  };

  host->registerIntent(QStringLiteral("camera.locate"), [tree, show](const QVariantMap& args) {
    show();
    tree->locate(args.value(QStringLiteral("camera")).toString());
  });

  if (net::SessionManager* s = ctx.session) {
    using State = net::SessionManager::State;
    QObject::connect(s, &net::SessionManager::sseEvent, tree, &CameraTree::handleSse);
    QObject::connect(s, &net::SessionManager::stateChanged, tree,
                     [tree](State st) { tree->setSwitching(st == State::Reconnecting); });
    // 다른 노드로 옮겼거나 다시 로그인했으면 목록 · 상태를 새로 읽는다
    auto fresh = [tree] {
      tree->setSwitching(false);
      tree->reload();
    };
    QObject::connect(s, &net::SessionManager::sessionRestored, tree, fresh);
    QObject::connect(s, &net::SessionManager::loggedIn, tree, fresh);
  }
  if (QAction* a = ctx.actions ? ctx.actions->action(QStringLiteral("tree.search")) : nullptr)
    QObject::connect(a, &QAction::triggered, tree, [tree, show] {
      show();
      tree->focusSearch();
    });
  tree->reload();
}

}  // namespace nvr::client::screens
