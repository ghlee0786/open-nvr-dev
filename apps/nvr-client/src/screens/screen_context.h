#pragma once
// 화면 모듈이 받는 것 전부 — 화면은 이것과 ScreenHost 만 쓰고 AppController · 다른 화면 모듈을 직접 건드리지 않는다.
// 포인터는 모두 AppController 가 소유하며 앱이 끝날 때까지 산다.
namespace nvr::client::net {
class SessionManager;
class RestClient;
}  // namespace nvr::client::net
namespace nvr::client::layout {
class LayoutModel;
class LayoutSync;
}  // namespace nvr::client::layout
namespace nvr::client::actions {
class ActionRegistry;
}
namespace nvr::client::ui {
class MainWindow;
}
namespace nvr::client::monitors {
class WindowManager;
}
namespace nvr::client::app {
class AppLiveSource;
}

namespace nvr::client::screens {

class ScreenHost;

struct ScreenContext {
  net::SessionManager* session = nullptr;
  net::RestClient* rest = nullptr;
  layout::LayoutModel* model = nullptr;
  layout::LayoutSync* sync = nullptr;
  actions::ActionRegistry* actions = nullptr;
  ui::MainWindow* window = nullptr;
  monitors::WindowManager* windows = nullptr;
  app::AppLiveSource* live = nullptr;
  ScreenHost* host = nullptr;
};

}  // namespace nvr::client::screens
