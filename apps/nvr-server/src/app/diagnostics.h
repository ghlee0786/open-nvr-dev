#pragma once
// 진단 패키지(PRD R22.3 · 작업 목록 O14): POST /api/v1/system/diagnostics {reason(필수), password?}.
// 권한 system.config · 사유가 없으면 400 · 감사 system.diagnostics(사유 · 파일 수 · 패키지 해시). 응답은 zip 내려받기이고
// password 를 주면 diag_package.h 의 암호화 형식이다(패키지 만드는 논리 · 형식도 diag_package.h/.cpp).
#include "api/api_server.h"
#include "api/route_context.h"

namespace nvr::server::app {

// registerCoreRoutes 바로 뒤에 부른다.
void registerDiagnosticsRoutes(api::ApiServer& api, api::RouteContext& ctx);

}  // namespace nvr::server::app
