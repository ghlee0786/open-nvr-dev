#pragma once
// 자가 진단(PRD R22.2 · 작업 목록 O13): nvr-server --doctor · GET /api/v1/system/doctor · 시동 진단. 지금은 자리만 있다 —
// 본문은 O13 카드가 채운다(점검 논리는 doctor_checks.h/.cpp).
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "api/route_context.h"
#include "app/config.h"

namespace nvr::server::app {

// nvr-server --doctor [인자…]. 종료 코드를 돌려준다.
int runDoctorCommand(const Config& cfg, const std::vector<std::string>& args);
// registerCoreRoutes 바로 뒤에 부른다.
void registerDoctorRoutes(api::ApiServer& api, api::RouteContext& ctx);
// 서비스 시동 때 진단 — 조립을 마친 뒤 부른다.
void doctorStartup(api::RouteContext& ctx);
// 진단 결과 JSON(아직 없으면 null).
nlohmann::json doctorSnapshot(api::RouteContext& ctx);

}  // namespace nvr::server::app
