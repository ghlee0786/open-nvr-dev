#include "screens/installers.h"
#include "screens/region_group/region_group_page.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "region_group"(지역 · 그룹). settings.open {page} 로 연다.
// region_group.wizard = 카메라 추가 마법사 3/5 단계로 연다(머리줄에 단계 칩 · [이전] · [다음: 녹화 설정]).
// 다른 길(설정 목록 · settings.open)로 열면 마법사 표시는 꺼진다.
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
                          if (window)
                            QObject::connect(window, &ui::MainWindow::settingsPageOpened, page, [page](const QString& id) {
                              if (id == QLatin1String("region_group")) page->setWizard(false);
                            });
                          return page;
                        });
  host->registerIntent(QStringLiteral("region_group.wizard"), [host, window](const QVariantMap&) {
    host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("region_group")}});
    if (auto* page = window ? qobject_cast<RegionGroupPage*>(window->settingsPage(QStringLiteral("region_group"))) : nullptr)
      page->setWizard(true);
  });
}

}  // namespace nvr::client::screens
