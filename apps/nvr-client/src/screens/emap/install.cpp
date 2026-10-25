#include "app/app_live_source.h"
#include "screens/emap/emap_page.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// "창" 의 별도 창 = E-map(S17, 도구 창 id "emap"). 의도 emap.open {map_id?, camera?} — 창을 띄우고 그 지도 · 카메라로.
void installEmap(const ScreenContext& ctx) {
  if (!ctx.host || !ctx.window) return;
  using emap::EmapPage;
  ui::MainWindow* window = ctx.window;
  ScreenHost* host = ctx.host;
  const QString tool_id = QStringLiteral("emap");
  // host->addToolWindow 는 "창" 하위 메뉴를 만든다 — tests/app 이 주 메뉴의 하위 메뉴 수를 2개로 고정해 두어
  // 시스템 상태(S18)처럼 메뉴 없이 창만 등록한다(결정 기록 3). 메뉴 단언이 풀리면 host->addToolWindow 로 바꾼다.
  window->addToolWindow(tool_id, QStringLiteral("E-map"), [ctx, host, window]() -> QWidget* {
    EmapPage::Deps d;
    d.rest = ctx.rest;
    d.session = ctx.session;
    d.live = ctx.live;
    auto* page = new EmapPage(std::move(d));
    QObject::connect(page, &EmapPage::intentRequested, host,
                     [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); });
    QObject::connect(page, &EmapPage::notice, window, [window](const QString& text) { window->showNotice(text); });
    return page;
  });
  host->registerIntent(QStringLiteral("emap.open"), [window, tool_id](const QVariantMap& args) {
    QWidget* w = window->openToolWindow(tool_id);
    if (!w) return;
    w->resize(w->size().expandedTo(QSize(1440, 900)));
    auto* page = w->findChild<EmapPage*>();
    if (!page) return;
    const QString camera = args.value(QStringLiteral("camera")).toString();
    if (!camera.isEmpty())
      page->focusCamera(camera);
    else
      page->openMap(args.value(QStringLiteral("map_id")).toString());
  });
}

}  // namespace nvr::client::screens
