#include "screens/installers.h"
#include "screens/login/lock_manager.h"
#include "screens/screen_host.h"

namespace nvr::client::screens {

// 로그인 화면(S0) 자체는 로그인 전에 app::LoginDialog 가 띄운다. 여기서는 로그인 뒤의 잠금만 붙인다:
// 화면 잠금(session.lock · app.lock · 유휴) · 조작 잠금 덮개(session.controlLock, S1-18).
void installLogin(const ScreenContext& ctx) { new login::LockManager(ctx, ctx.host); }

}  // namespace nvr::client::screens
