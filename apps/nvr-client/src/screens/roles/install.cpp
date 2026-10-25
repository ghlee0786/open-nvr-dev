#include "screens/installers.h"
#include "screens/roles/roles_page.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "roles"(사용자 · 권한). settings.open {page: "roles"} 로 연다.
void installRoles(const ScreenContext& ctx) {
  if (!ctx.host) return;
  ui::MainWindow* window = ctx.window;
  ctx.host->addSettingsPage(QStringLiteral("roles"), QStringLiteral("사용자 · 권한"), QStringLiteral("보안"),
                            [ctx, window]() -> QWidget* {
                              auto* page = new roles::RolesPage({ctx.rest, ctx.session});
                              QObject::connect(page, &roles::RolesPage::notice, page, [window](const QString& text) {
                                if (window) window->showNotice(text);
                              });
                              return page;
                            });
}

}  // namespace nvr::client::screens
