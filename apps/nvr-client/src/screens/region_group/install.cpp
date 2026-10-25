#include "screens/installers.h"
#include "screens/region_group/region_group_page.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "region_group"(지역 · 그룹). settings.open {page} 로 연다 — 카메라 추가 마법사의 [다음: 지역 · 그룹] 도 이것.
void installRegionGroup(const ScreenContext& ctx) {
  if (!ctx.host) return;
  using region_group::RegionGroupPage;
  ScreenHost* host = ctx.host;
  ui::MainWindow* window = ctx.window;
  host->addSettingsPage(QStringLiteral("region_group"), QStringLiteral("지역 · 그룹"), QStringLiteral("카메라"),
                        [ctx, host, window]() -> QWidget* {
                          auto* page = new RegionGroupPage({ctx.rest, ctx.session});
                          QObject::connect(page, &RegionGroupPage::intentRequested, host,
                                           [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); });
                          QObject::connect(page, &RegionGroupPage::notice, host, [window](const QString& text) {
                            if (window) window->showNotice(text);
                          });
                          return page;
                        });
}

}  // namespace nvr::client::screens
