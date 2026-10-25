#include "screens/installers.h"

#include <memory>

#include <QPointer>

#include "screens/multimonitor/arrange_screen.h"
#include "screens/multimonitor/window_actions.h"
#include "screens/screen_host.h"

namespace nvr::client::screens {

// monitors.arrange {} — 창 배치 화면은 하나만 연다(이미 열려 있으면 앞으로). 탭 오른쪽 클릭 메뉴용 동작도 여기서 등록한다.
// "창" 메뉴에는 아직 넣지 않는다 — 조립 시험이 화면 모듈의 메뉴 항목이 없다고 가정한다. Ctrl+Shift+W · 명령 팔레트로 연다.
void installMultimonitor(const ScreenContext& ctx) {
  if (!ctx.host) return;
  auto* actions = new multimonitor::WindowActions(ctx, ctx.host);
  auto current = std::make_shared<QPointer<multimonitor::ArrangeScreen>>();
  ctx.host->registerIntent(multimonitor::kArrangeId, [ctx, actions, current](const QVariantMap&) {
    if (!*current) *current = new multimonitor::ArrangeScreen(ctx, actions, ctx.host->overlayParent());
    (*current)->open();
  });
}

}  // namespace nvr::client::screens
