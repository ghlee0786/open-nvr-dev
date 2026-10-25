#include "screens/installers.h"

#include "screens/live/live_page.h"
#include "screens/live/live_screen.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 라이브 화면(LivePage)은 조립이 먼저 만들어 작업 공간에 넣어 두었다 — 그 화면에 나머지를 붙인다.
void installLive(const ScreenContext& ctx) {
  auto* page = ctx.window ? ctx.window->findChild<live::LivePage*>(QStringLiteral("livePage")) : nullptr;
  if (!page || page->findChild<live::LiveScreen*>()) return;
  new live::LiveScreen(ctx, page, page);
}

}  // namespace nvr::client::screens
