#include <memory>

#include "net/session_manager.h"
#include "screens/audit/audit_page.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "audit"(관리 › 감사, S20). settings.open {page: "audit"} 또는 의도 audit.open 으로 연다.
// 캔버스 · 스토리보드 S20-04: "audit.view 가 없으면 메뉴에 나오지 않고, 주소로 열면 권한 없음 카드만 보입니다."
//   - 설정 목록에는 audit.view 를 가진 세션이 로그인했을 때 처음 넣는다(그 전에는 목록에 없다).
//   - 의도 audit.open(주소로 열기)은 권한과 상관없이 페이지를 넣고 연다 — 페이지가 권한 없음 카드만 보인다.
//   - 로그아웃하면 목록 · 메뉴에서 뺀다(ScreenHost::removeSettingsPage) — 다른 사용자가 같은 창에 로그인해도 남지 않는다.
// "관리 › 감사…" 메뉴 항목은 addSettingsPage 가 넣으므로 설정 목록과 같이 audit.view 가 있을 때만 생긴다.
void installAudit(const ScreenContext& ctx) {
  if (!ctx.host) return;
  ScreenHost* host = ctx.host;
  ui::MainWindow* window = ctx.window;
  net::SessionManager* session = ctx.session;
  auto added = std::make_shared<bool>(false);
  auto ensure = [ctx, window, host, added] {
    if (*added) return;
    *added = true;
    host->addSettingsPage(QStringLiteral("audit"), QStringLiteral("감사"), QStringLiteral("관리"),
                          [ctx, window]() -> QWidget* {
                            audit::AuditPage::Deps deps;
                            deps.rest = ctx.rest;
                            deps.session = ctx.session;
                            auto* page = new audit::AuditPage(std::move(deps));
                            QObject::connect(page, &audit::AuditPage::notice, page, [window](const QString& text) {
                              if (window) window->showNotice(text);
                            });
                            return page;
                          });
  };
  const QString perm = QStringLiteral("audit.view");
  if (session) {
    if (session->hasGlobalPermission(perm)) ensure();
    QObject::connect(session, &net::SessionManager::stateChanged, host, [host, added](net::SessionManager::State s) {
      if (s != net::SessionManager::State::LoggedOut || !*added) return;
      *added = false;
      host->removeSettingsPage(QStringLiteral("audit"));
    });
    QObject::connect(session, &net::SessionManager::loggedIn, host, [session, perm, ensure] {
      if (session->hasGlobalPermission(perm)) ensure();
    });
  }
  host->registerIntent(QStringLiteral("audit.open"), [host, ensure](const QVariantMap&) {
    ensure();
    host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("audit")}});
  });
}

}  // namespace nvr::client::screens
