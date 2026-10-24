#include <QAction>
#include <QKeySequence>

#include "actions/action_registry.h"
#include "screens/discovery/discovery_wizard.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 카메라 추가 마법사 — 설정 페이지 "discovery". camera.add {} · Ctrl+Shift+D 가 그 페이지를 연다.
// "카메라" 메뉴(addMenuAction)는 넣지 않는다 — tests/app 이 주 메뉴의 하위 메뉴 수를 2개로 고정해 두었다.
void installDiscovery(const ScreenContext& ctx) {
  if (!ctx.host) return;
  using discovery::DiscoveryWizard;
  ScreenHost* host = ctx.host;
  ui::MainWindow* window = ctx.window;
  net::RestClient* rest = ctx.rest;

  host->addSettingsPage(QStringLiteral("discovery"), QStringLiteral("카메라 추가"), QStringLiteral("카메라"),
                        [rest, window, host]() -> QWidget* {
                          DiscoveryWizard::Deps deps;
                          deps.rest = rest;
                          auto* wizard = new DiscoveryWizard(deps);
                          QObject::connect(wizard, &DiscoveryWizard::intentRequested, host,
                                           [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); });
                          if (window) {
                            QObject::connect(wizard, &DiscoveryWizard::notice, window,
                                             [window](const QString& text) { window->showNotice(text); });
                            // 닫기 = 마법사를 처음으로 되돌리고 라이브로(다음에 열면 다시 자동 검색)
                            QObject::connect(wizard, &DiscoveryWizard::closeRequested, window, [wizard, window] {
                              wizard->reset();
                              window->setWorkspace(Workspace::Live);
                            });
                          }
                          return wizard;
                        });
  host->registerIntent(QStringLiteral("camera.add"), [host](const QVariantMap&) {
    host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("discovery")}});
  });
  if (ctx.actions) {
    QAction* add = ctx.actions->add(
        {QStringLiteral("camera.add"), QStringLiteral("카메라 추가"), QKeySequence(QStringLiteral("Ctrl+Shift+D")), actions::Scope::Global});
    QObject::connect(add, &QAction::triggered, host, [host] { host->invoke(QStringLiteral("camera.add")); });
  }
}

}  // namespace nvr::client::screens
