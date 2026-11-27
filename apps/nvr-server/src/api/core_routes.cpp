#include "api/core_routes.h"

#include <deque>
#include <memory>
#include <mutex>

namespace nvr::server::api {

void registerCoreRoutes(ApiServer& api, RouteContext& ctx) {
  registerAuthRoutes(api, ctx);
  registerUserRoutes(api, ctx);
  registerCameraRoutes(api, ctx);
  registerSystemRoutes(api, ctx);
  registerSecurityRoutes(api, ctx);
  registerCameraSubnetRoutes(api, ctx);
  registerAuditRoutes(api, ctx);
  registerAdminRoutes(api, ctx);
  registerSseRoutes(api, ctx);
  registerDiagRoutes(api, ctx);
  registerSnapshotRoutes(api, ctx);
  registerExportRoutes(api, ctx);
  registerIntegrityRoutes(api, ctx);
  registerNetfilterRoutes(api, ctx);
  registerConfigBackupRoutes(api, ctx);
  registerCryptoRoutes(api, ctx);
  registerKeyRoutes(api, ctx);
  registerTlsRoutes(api, ctx);
  registerStorageRoutes(api, ctx);
  registerMediaEndpointRoutes(api, ctx);
  registerEventGetRoutes(api, ctx);
  registerEffectiveRoutes(api, ctx);
  registerEventRuleRoutes(api, ctx);
  registerAlarmRoutes(api, ctx);
  registerBookmarkRoutes(api, ctx);
}

void registerCoreRoutes(ApiServer& api, const CoreDeps& deps) {
  // 라우트가 RouteContext 를 참조로 붙잡는데 옛 호출부는 그 수명을 맡지 않는다 — 프로세스가 끝날 때까지 둔다
  // (시험에서 ApiServer 하나에 한 번씩만 불리므로 작다).
  static std::mutex mu;
  static std::deque<std::unique_ptr<RouteContext>> kept;
  auto ctx = std::make_unique<RouteContext>();
  ctx->db = &deps.db;
  ctx->auth = &deps.auth;
  ctx->perms = &deps.perms;
  ctx->audit = &deps.audit;
  ctx->secrets = deps.secrets;
  RouteContext& ref = *ctx;
  {
    std::lock_guard lk(mu);
    kept.push_back(std::move(ctx));
  }
  registerCoreRoutes(api, ref);
}

}  // namespace nvr::server::api
