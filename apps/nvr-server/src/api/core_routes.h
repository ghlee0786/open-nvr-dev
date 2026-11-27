#pragma once
// 핵심 관리 라우트(계약 5, PRD R12). 쓰기 라우트는 해당 전역 권한을 검사하고 감사 로그를 남긴다.
// 등록 함수는 파일 하나에 하나씩(api/routes_*.cpp · api/sse.cpp) 두고, registerCoreRoutes 가 정해진 순서로 부른다.
#include <functional>
#include <vector>

#include "api/api_server.h"
#include "api/route_context.h"
#include "nvrcore/dto.h"

namespace nvr::server::api {

void registerAuthRoutes(ApiServer& api, RouteContext& ctx);      // auth · me · me/layout
void registerUserRoutes(ApiServer& api, RouteContext& ctx);      // users · roles · groups · regions · 멤버
void registerCameraRoutes(ApiServer& api, RouteContext& ctx);    // cameras · cameras/:id/recording
void registerSystemRoutes(ApiServer& api, RouteContext& ctx);    // system/health
void registerSecurityRoutes(ApiServer& api, RouteContext& ctx);  // 보안 정책 · 관리 단말
void registerCameraSubnetRoutes(ApiServer& api, RouteContext& ctx);  // system/camera-subnets(R15)
void registerAuditRoutes(ApiServer& api, RouteContext& ctx);     // audit
void registerAdminRoutes(ApiServer& api, RouteContext& ctx);
void registerSseRoutes(ApiServer& api, RouteContext& ctx);
void registerDiagRoutes(ApiServer& api, RouteContext& ctx);
void registerSnapshotRoutes(ApiServer& api, RouteContext& ctx);
void registerExportRoutes(ApiServer& api, RouteContext& ctx);
void registerIntegrityRoutes(ApiServer& api, RouteContext& ctx);
void registerNetfilterRoutes(ApiServer& api, RouteContext& ctx);     // system/netfilter
void registerConfigBackupRoutes(ApiServer& api, RouteContext& ctx);  // system/config-backup · config-restore
void registerCryptoRoutes(ApiServer& api, RouteContext& ctx);        // system/crypto · selftest · reinit
void registerKeyRoutes(ApiServer& api, RouteContext& ctx);           // keys · keys/kek · keys/backup
void registerTlsRoutes(ApiServer& api, RouteContext& ctx);           // system/tls · csr · certificate · activate · self-signed
void registerStorageRoutes(ApiServer& api, RouteContext& ctx);       // storage/volumes · storage/event-targets
void registerMediaEndpointRoutes(ApiServer& api, RouteContext& ctx); // media-endpoints(묶음)
void registerEventGetRoutes(ApiServer& api, RouteContext& ctx);      // events/:id(events/stream 뒤)
void registerEffectiveRoutes(ApiServer& api, RouteContext& ctx);     // users/:id/effective
void registerEventRuleRoutes(ApiServer& api, RouteContext& ctx);  // event-rules(S19 저장 — 실행은 다음 장)
void registerAlarmRoutes(ApiServer& api, RouteContext& ctx);         // alarms · alarms/:id/claim · resolve · escalate
void registerBookmarkRoutes(ApiServer& api, RouteContext& ctx);      // bookmarks(S21)

// 위 등록 함수를 모두 부른다. ctx 는 api 가 멈출 때까지 살아 있어야 한다.
void registerCoreRoutes(ApiServer& api, RouteContext& ctx);

// 옛 호출 형태 — 시험이 쓴다. RouteContext 를 만들어 프로세스가 끝날 때까지 둔다. cluster_nodes 는 쓰지 않는다
// (노드 목록은 RouteContext::cluster 에서 얻는다).
struct CoreDeps {
  db::Database& db;
  auth::AuthService& auth;
  auth::PermissionEvaluator& perms;
  auth::AuditLog& audit;
  nvr::server::ISecretBox* secrets;
  std::function<std::vector<nvr::dto::ClusterNode>()> cluster_nodes;
};

void registerCoreRoutes(ApiServer& api, const CoreDeps& deps);

}  // namespace nvr::server::api
