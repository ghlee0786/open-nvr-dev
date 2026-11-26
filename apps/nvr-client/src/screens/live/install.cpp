#include "screens/installers.h"

#include "screens/live/live_page.h"
#include "net/session_manager.h"
#include "screens/live/live_screen.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 라이브 화면(LivePage)은 조립이 먼저 만들어 작업 공간에 넣어 두었다 — 그 화면에 나머지를 붙인다.
void installLive(const ScreenContext& ctx) {
  auto* page = ctx.window ? ctx.window->findChild<live::LivePage*>(QStringLiteral("livePage")) : nullptr;
  if (!page || page->findChild<live::LiveScreen*>()) return;
  auto* screen = new live::LiveScreen(ctx, page, page);
  // 로그아웃 — 앞 사용자의 것을 다음 사용자에게 보이지 않는다(직무 분리)
  if (ctx.session)
    QObject::connect(ctx.session, &net::SessionManager::stateChanged, screen, [screen](net::SessionManager::State s) {
      if (s == net::SessionManager::State::LoggedOut) screen->signedOut();
    });
}

}  // namespace nvr::client::screens
