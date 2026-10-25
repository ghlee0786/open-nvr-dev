#include "e2e/e2e_driver.h"

namespace nvr::client::e2e {

// X11 · Wayland 의 실제 입력 주입은 아직 없다 — 합성 이벤트로 끈다(QDrag 는 Qt 이벤트 루프 안에서 돌아 그대로 따른다).
bool nativeDrag(QPoint, QPoint, std::function<void()>) { return false; }

}  // namespace nvr::client::e2e
