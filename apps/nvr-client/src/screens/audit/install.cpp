#include "screens/audit/audit_page.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "audit"(관리 › 감사, S20). settings.open {page: "audit"} 또는 의도 audit.open 으로 연다.
// audit.view 가 없으면 페이지는 권한 없음 카드만 보인다(설정 목록에서 숨기는 것은 공용 MainWindow 의 일 — 보고에 적음).
// "관리" 메뉴(addMenuAction)는 넣지 않는다 — tests/app 이 주 메뉴의 하위 메뉴 수를 2개로 고정해 두었다(다른 화면과 같은 결정).
void installAudit(const ScreenContext& ctx) {
  if (!ctx.host) return;
  ui::MainWindow* window = ctx.window;
  ctx.host->addSettingsPage(QStringLiteral("audit"), QStringLiteral("감사"), QStringLiteral("관리"),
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
  ScreenHost* host = ctx.host;
  host->registerIntent(QStringLiteral("audit.open"), [host](const QVariantMap&) {
    host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("audit")}});
  });
}

}  // namespace nvr::client::screens
