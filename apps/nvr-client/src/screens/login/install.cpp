#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/login/lock_manager.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 로그인 화면(S0) 자체는 로그인 전에 app::LoginDialog 가 띄운다. 여기서는 로그인 뒤의 잠금만 붙인다:
// 화면 잠금(session.lock · app.lock · 유휴) · 조작 잠금 덮개(session.controlLock, S1-18).
// 로그아웃 때는 만든 설정 페이지 · 도구 창을 모두 버린다(spare 16 — 화면마다 고치지 않고 세션 경계 한 곳에서).
void installLogin(const ScreenContext& ctx) {
  new login::LockManager(ctx, ctx.host);
  if (!ctx.session || !ctx.window) return;
  ui::MainWindow* window = ctx.window;
  QObject::connect(ctx.session, &net::SessionManager::stateChanged, window, [window](net::SessionManager::State s) {
    if (s == net::SessionManager::State::LoggedOut) window->dropBuiltPages();
  });
}

}  // namespace nvr::client::screens
