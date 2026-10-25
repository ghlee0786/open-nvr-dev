#include "screens/installers.h"
#include "screens/screen_host.h"
#include "screens/storage_cluster/cluster_page.h"
#include "screens/storage_cluster/storage_page.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "storage"(저장소 · 키, S13) · "cluster"(이중화, S14). settings.open {page: "storage" | "cluster"} 로 연다.
void installStorageCluster(const ScreenContext& ctx) {
  if (!ctx.host) return;
  ui::MainWindow* window = ctx.window;
  auto notice = [window](const QString& text) {
    if (window) window->showNotice(text);
  };
  ctx.host->addSettingsPage(QStringLiteral("storage"), QStringLiteral("저장소 · 키"), QStringLiteral("시스템"), [ctx, notice]() -> QWidget* {
    auto* page = new storage_cluster::StoragePage({ctx.rest, ctx.session});
    QObject::connect(page, &storage_cluster::StoragePage::notice, page, notice);
    return page;
  });
  ctx.host->addSettingsPage(QStringLiteral("cluster"), QStringLiteral("이중화"), QStringLiteral("시스템"), [ctx, notice]() -> QWidget* {
    auto* page = new storage_cluster::ClusterPage({ctx.rest, ctx.session});
    QObject::connect(page, &storage_cluster::ClusterPage::notice, page, notice);
    return page;
  });
}

}  // namespace nvr::client::screens
