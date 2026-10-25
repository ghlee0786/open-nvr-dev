#pragma once
// 진단 패키지(PRD R22.3 · 작업 목록 O14): POST /api/v1/system/diagnostics. 지금은 자리만 있다 — 본문은 O14 카드가 채운다
// (패키지 만드는 논리는 diag_package.h/.cpp).
#include "api/api_server.h"
#include "api/route_context.h"

namespace nvr::server::app {

// registerCoreRoutes 바로 뒤에 부른다.
void registerDiagnosticsRoutes(api::ApiServer& api, api::RouteContext& ctx);

}  // namespace nvr::server::app
