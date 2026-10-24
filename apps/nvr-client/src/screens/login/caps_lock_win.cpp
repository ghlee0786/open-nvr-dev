#include <windows.h>

#include "screens/login/login_rules.h"

namespace nvr::client::screens::login {

std::optional<bool> capsLockState() { return (GetKeyState(VK_CAPITAL) & 1) != 0; }

}  // namespace nvr::client::screens::login
