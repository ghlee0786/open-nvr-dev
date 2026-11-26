#include <QApplication>

#include "screens/health/diagnostics_page.h"
#include "screens/health/health_page.h"
#include "screens/health/live_probe.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 진단 작업 공간 = 스트림 진단(S7), "창" 의 별도 창 = 시스템 상태(S18).
// 의도 camera.diagnose {camera} · system.health {}. 라이브 타일 오른쪽 클릭 → [스트림 진단].
void installHealth(const ScreenContext& ctx) {
  using health::DiagnosticsPage;
  using health::HealthPage;

  ui::MainWindow* window = ctx.window;
  ScreenHost* host = ctx.host;
  auto intent = [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); };

  // 권한 — 없는 동작은 숨기지 않고 비활성 + 툴팁(공통 규칙)
  net::SessionManager* session = ctx.session;
  auto can = [session](const QString& perm) { return !session || session->hasGlobalPermission(perm); };

  DiagnosticsPage::Deps deps;
  deps.rest = ctx.rest;
  deps.can = can;
  auto* page = new DiagnosticsPage(std::move(deps));
  host->setWorkspacePage(Workspace::Diagnostics, page);
  page->refreshCameras();
  QObject::connect(page, &DiagnosticsPage::intentRequested, host, intent);
  // 페이지는 앱 동안 하나 — 로그아웃하면 앞 사용자의 진단 결과를 비운다(다음 로그인 뒤 작업 공간에 올 때 다시 받는다)
  if (session) {
    QObject::connect(session, &net::SessionManager::stateChanged, page, [page](net::SessionManager::State s) {
      if (s == net::SessionManager::State::LoggedOut) page->signedOut();
    });
    // 진단 작업 공간에 머문 채 다시 로그인하면 workspaceChanged 가 오지 않는다 — 그때는 여기서 다시 받는다
    QObject::connect(session, &net::SessionManager::loggedIn, page, [page, window] {
      if (window->workspace() == Workspace::Diagnostics) page->refreshCameras();
    });
  }
  // 다른 화면에서 카메라가 바뀌었을 수 있으므로 이 작업 공간에 올 때 목록을 다시 받는다
  QObject::connect(window, &ui::MainWindow::workspaceChanged, page, [page](Workspace w) {
    if (w == Workspace::Diagnostics) page->refreshCameras();
  });
  host->registerIntent(QStringLiteral("camera.diagnose"), [page, window](const QVariantMap& args) {
    window->setWorkspace(Workspace::Diagnostics);
    const QString camera = args.value(QStringLiteral("camera")).toString();
    if (!camera.isEmpty()) page->setCamera(camera);
  });
  qApp->installEventFilter(new health::TileMenuFilter(
      [host](const QString& camera) { host->invoke(QStringLiteral("camera.diagnose"), {{QStringLiteral("camera"), camera}}); },
      page));

  // "창 › 시스템 상태"(window.tool.health) — 도구 메뉴에도 같은 동작이 있다(app/menu_catalog.cpp)
  const QString tool_id = QStringLiteral("health");
  net::RestClient* rest = ctx.rest;
  host->addToolWindow(tool_id, QStringLiteral("시스템 상태"), [rest, host, intent, can, session] {
    HealthPage::Deps d;
    d.rest = rest;
    d.can = can;
    auto* p = new HealthPage(std::move(d));
    QObject::connect(p, &HealthPage::intentRequested, host, intent);
    // 페이지는 앱 동안 하나 — 세션이 바뀌면 자체시험 줄의 보임을 다시 정하고 앞 사용자의 결과를 비운다(리뷰2 20ba M1)
    if (session) {
      QObject::connect(session, &net::SessionManager::stateChanged, p, [p](net::SessionManager::State s) {
        if (s == net::SessionManager::State::LoggedOut) p->resetServerSelftest();
      });
      QObject::connect(session, &net::SessionManager::loggedIn, p, [p] { p->resetServerSelftest(); });
    }
    return p;
  });
  host->registerIntent(QStringLiteral("system.health"), [window, tool_id](const QVariantMap&) {
    if (QWidget* w = window->openToolWindow(tool_id)) w->resize(w->size().expandedTo(QSize(1280, 820)));
  });
}

}  // namespace nvr::client::screens
