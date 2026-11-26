#include <memory>

#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "screens/storage_cluster/cluster_page.h"
#include "screens/storage_cluster/config_backup_page.h"
#include "screens/storage_cluster/storage_page.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 설정 페이지 "storage"(저장소 · 키, S13) · "cluster"(이중화, S14). settings.open {page: "storage" | "cluster"} 로 연다.
// 설정 페이지 "config_backup"(설정 백업, V7a) — system.config 가 있는 사용자만 목록에 생기고 로그아웃하면 뺀다(서버 403 에 기대지 않는다).
void installStorageCluster(const ScreenContext& ctx) {
  if (!ctx.host) return;
  ui::MainWindow* window = ctx.window;
  auto notice = [window](const QString& text) {
    if (window) window->showNotice(text);
  };
  ctx.host->addSettingsPage(QStringLiteral("storage"), QStringLiteral("저장소 · 키"), QStringLiteral("시스템"), [ctx, notice]() -> QWidget* {
    auto* page = new storage_cluster::StoragePage({ctx.rest, ctx.session});
    QObject::connect(page, &storage_cluster::StoragePage::notice, page, notice);
    // 노드 연결 안 됨 띠의 [이중화 보기]
    ScreenHost* host = ctx.host;
    QObject::connect(page, &storage_cluster::StoragePage::openCluster, page,
                     [host] { host->invoke(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("cluster")}}); });
    return page;
  });
  ctx.host->addSettingsPage(QStringLiteral("cluster"), QStringLiteral("이중화"), QStringLiteral("시스템"), [ctx, notice]() -> QWidget* {
    auto* page = new storage_cluster::ClusterPage({ctx.rest, ctx.session});
    QObject::connect(page, &storage_cluster::ClusterPage::notice, page, notice);
    return page;
  });

  net::SessionManager* session = ctx.session;
  if (!session) return;
  ScreenHost* host = ctx.host;
  auto added = std::make_shared<bool>(false);
  auto ensure = [ctx, notice, host, added] {
    if (*added) return;
    *added = true;
    host->addSettingsPage(QStringLiteral("config_backup"), QStringLiteral("설정 백업"), QStringLiteral("시스템"), [ctx, notice]() -> QWidget* {
      storage_cluster::ConfigBackupPage::Deps deps;
      deps.rest = ctx.rest;
      auto* page = new storage_cluster::ConfigBackupPage(std::move(deps));
      QObject::connect(page, &storage_cluster::ConfigBackupPage::notice, page, notice);
      return page;
    });
  };
  const QString perm = QStringLiteral("system.config");
  if (session->hasGlobalPermission(perm)) ensure();
  QObject::connect(session, &net::SessionManager::loggedIn, host, [session, perm, ensure] {
    if (session->hasGlobalPermission(perm)) ensure();
  });
  QObject::connect(session, &net::SessionManager::stateChanged, host, [host, added](net::SessionManager::State s) {
    if (s != net::SessionManager::State::LoggedOut || !*added) return;
    *added = false;
    host->removeSettingsPage(QStringLiteral("config_backup"));
  });
}

}  // namespace nvr::client::screens
