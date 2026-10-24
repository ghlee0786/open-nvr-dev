#include "screens/login/login_rules.h"

namespace nvr::client::screens::login {

// X11 · Wayland 에 공통으로 물어볼 길이 없다 — 화면이 입력한 글자로 짐작한다.
std::optional<bool> capsLockState() { return std::nullopt; }

}  // namespace nvr::client::screens::login
