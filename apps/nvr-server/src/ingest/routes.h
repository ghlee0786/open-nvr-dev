#pragma once
// 수집 REST(계약 7): GET /api/v1/cameras/:id/diagnostics (camera.manage) — 스트림 진단 화면(PRD R3.3)
#include "api/api_server.h"
#include "ingest/camera_session_manager.h"

namespace nvr::server::ingest {

void registerRoutes(api::ApiServer& api, CameraSessionManager& sessions);

}  // namespace nvr::server::ingest
