#include <memory>

#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/roles/netfilter_page.h"
#include "screens/roles/roles_page.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "roles"(사용자 · 권한). settings.open {page: "roles"} 로 연다.
// 설정 페이지 "netfilter"(접속 허용 · 차단, V6) — system.config 가 있는 사용자만 목록에 생기고 로그아웃하면 뺀다(서버 403 에 기대지 않는다).
void installRoles(const ScreenContext& ctx) {
  if (!ctx.host) return;
  ui::MainWindow* window = ctx.window;
  ScreenHost* host = ctx.host;
  host->addSettingsPage(QStringLiteral("roles"), QStringLiteral("사용자 · 권한"), QStringLiteral("보안"),
                        [ctx, window]() -> QWidget* {
                          auto* page = new roles::RolesPage({ctx.rest, ctx.session});
                          QObject::connect(page, &roles::RolesPage::notice, page, [window](const QString& text) {
                            if (window) window->showNotice(text);
                          });
                          return page;
                        });

  net::SessionManager* session = ctx.session;
  if (!session) return;
  auto added = std::make_shared<bool>(false);
  auto ensure = [ctx, window, host, added] {
    if (*added) return;
    *added = true;
    host->addSettingsPage(QStringLiteral("netfilter"), QStringLiteral("접속 허용 · 차단"), QStringLiteral("보안"),
                          [ctx, window]() -> QWidget* {
                            roles::NetfilterPage::Deps deps;
                            deps.rest = ctx.rest;
                            auto* page = new roles::NetfilterPage(std::move(deps));
                            QObject::connect(page, &roles::NetfilterPage::notice, page, [window](const QString& text) {
                              if (window) window->showNotice(text);
                            });
                            page->reload();
                            return page;
                          });
  };
  const QString perm = QStringLiteral("system.config");
  if (session->hasGlobalPermission(perm)) ensure();
  QObject::connect(session, &net::SessionManager::loggedIn, host, [session, perm, ensure] {
    if (session->hasGlobalPermission(perm)) ensure();
  });
  QObject::connect(session, &net::SessionManager::stateChanged, host, [host, added](net::SessionManager::State s) {
    if (s != net::SessionManager::State::LoggedOut || !*added) return;
    *added = false;
    host->removeSettingsPage(QStringLiteral("netfilter"));
  });
}

}  // namespace nvr::client::screens
