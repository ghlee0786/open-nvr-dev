#include "screens/installers.h"
#include "screens/login/lock_manager.h"
#include "screens/screen_host.h"

namespace nvr::client::screens {

// 로그인 화면 자체는 app::LoginDialog 가 띄운다. 여기서는 로그인 뒤의 잠금 · 비밀번호 변경 단계를 붙인다.
void installLogin(const ScreenContext& ctx) {
  auto* locks = new login::LockManager(ctx, ctx.host);
  locks->setObjectName(QStringLiteral("lockManager"));
}

}  // namespace nvr::client::screens
