#pragma once
// 수집 REST(계약 7): GET /api/v1/cameras/:id/diagnostics (camera.manage) — 스트림 진단 화면(PRD R3.3)
#include <functional>
#include <string>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "ingest/camera_session_manager.h"

namespace nvr::server::ingest {

// server_latency: 그 카메라의 서버 내부 지연 분포(R18.4, Media 가 준다). null 을 돌려주면 응답에 싣지 않는다.
void registerRoutes(api::ApiServer& api, CameraSessionManager& sessions,
                    std::function<nlohmann::json(const std::string& camera_id)> server_latency = {});

}  // namespace nvr::server::ingest
