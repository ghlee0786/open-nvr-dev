#include "screens/installers.h"
#include "screens/rules/rules_page.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "rules"(S19 이벤트 규칙) · 의도 'rules.open {rule_id?, camera?}' — 그 규칙을 고르고, 카메라가 있으면 그 카메라가
// 범위에 드는 규칙만 보인다. 메뉴(addMenuAction)는 넣지 않는다 — tests/app 이 주 메뉴의 하위 메뉴 수를 고정해 두었다(다른 화면과 같은 이유).
void installRules(const ScreenContext& ctx) {
  if (!ctx.host) return;
  ScreenHost* host = ctx.host;
  ui::MainWindow* window = ctx.window;
  host->addSettingsPage(QStringLiteral("rules"), QStringLiteral("이벤트 규칙"), QStringLiteral("이벤트"), [ctx, window, host]() -> QWidget* {
    auto* page = new rules::RulesPage({ctx.rest, ctx.session, {}});
    QObject::connect(page, &rules::RulesPage::notice, page, [window](const QString& text) {
      if (window) window->showNotice(text);
    });
    // [전후 비교] → 이벤트 검색(S6) 의도
    QObject::connect(page, &rules::RulesPage::intentRequested, page,
                     [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); });
    return page;
  });
  host->registerIntent(QStringLiteral("rules.open"), [host, window](const QVariantMap& args) {
    host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("rules")}});
    auto* page = window ? qobject_cast<rules::RulesPage*>(window->settingsPage(QStringLiteral("rules"))) : nullptr;
    if (!page) return;
    page->setCameraFilter(args.value(QStringLiteral("camera")).toString());
    if (const QString id = args.value(QStringLiteral("rule_id")).toString(); !id.isEmpty()) page->openRule(id);
  });
}

}  // namespace nvr::client::screens
