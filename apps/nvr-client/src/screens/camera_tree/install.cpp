#include <QAction>
#include <QChildEvent>
#include <QDockWidget>
#include <QPointer>

#include "actions/action_registry.h"
#include "net/session_manager.h"
#include "screens/camera_tree/camera_tree.h"
#include "screens/installers.h"
#include "screens/screen_host.h"

namespace nvr::client::screens {

namespace {

// 잠금 덮개가 주 창 위에 보이는 동안 트리도 잠근다 — 덮개는 잠금 모듈이 만들고 풀릴 때 지운다. 다른 화면 모듈을
// 직접 부르지 않도록 덮개가 붙는 위젯의 자식 이벤트만 본다.
//   조작 잠금 "S1-18"(투명 + 띠 "S1-18-bar") → 흐리게 · 입력 버림 · 띠가 덮는 만큼 머리를 아래로
//   화면 잠금 "S0-lock"(불투명)               → 트리를 불투명하게 가림 · 입력 버림(떼어 낸 도크 창은 주 창 덮개 밖이다)
class LockWatch : public QObject {
 public:
  LockWatch(QWidget* overlay_parent, camera_tree::CameraTree* tree) : QObject(tree), tree_(tree) {
    overlay_parent->installEventFilter(this);
  }

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::ChildPolished) {
      QObject* child = static_cast<QChildEvent*>(event)->child();
      const bool control = child && child->objectName() == QLatin1String("S1-18");
      const bool screen = child && child->objectName() == QLatin1String("S0-lock");
      if ((control || screen) && !covers_.contains(child)) {
        covers_ << child;
        QPointer<camera_tree::CameraTree> tree = tree_;
        if (control) tree_->setControlLocked(true, child->findChild<QWidget*>(QStringLiteral("S1-18-bar")));
        else tree_->setScreenLocked(true);
        connect(child, &QObject::destroyed, this, [this, tree, child, control] {
          covers_.removeAll(child);
          if (!tree) return;
          if (control) tree->setControlLocked(false);
          else tree->setScreenLocked(false);
        });
      }
    }
    return QObject::eventFilter(watched, event);
  }

 private:
  camera_tree::CameraTree* tree_;
  QList<QObject*> covers_;
};

// 캔버스에는 도크 제목 줄이 없다(머리 "카메라 · n/m · ?" 가 곧 제목) — 붙어 있는 동안은 빈 제목 줄, 떠 있는 동안은
// 기본 제목 줄(창을 옮기고 두 번 눌러 다시 붙인다). 떼기 = 머리 두 번 누름(CameraTree::detachRequested).
void applyTitleBar(QDockWidget* dock) {
  QWidget* old = dock->titleBarWidget();
  if (dock->isFloating() == !old) return;
  dock->setTitleBarWidget(dock->isFloating() ? nullptr : new QWidget(dock));
  if (old) old->deleteLater();
}

}  // namespace

// 왼쪽 도크 "cameraTree"(S1-08) · 의도 'camera.locate {camera}' · 기본 동작 tree.search(Ctrl+Shift+F) = 검색 칸.
// 세션: 로그인 · 전환 끝 = 다시 읽기, 전환 중(Reconnecting) = 주기 갱신 멈춤(트리는 그대로), SSE = 상태 반영.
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
  if (dock) {
    applyTitleBar(dock);
    QObject::connect(dock, &QDockWidget::topLevelChanged, tree, [dock, tree] {
      applyTitleBar(dock);
      tree->updateLockGap();  // 떼어 내면 주 창 잠금 띠와 겹치지 않는다
    });
    QObject::connect(tree, &CameraTree::detachRequested, dock, [dock] {
      if (dock->features() & QDockWidget::DockWidgetFloatable) dock->setFloating(!dock->isFloating());
    });
  }

  if (QWidget* over = host->overlayParent()) new LockWatch(over, tree);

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
