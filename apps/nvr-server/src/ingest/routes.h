#pragma once
// 수집 REST(계약 7): GET /api/v1/cameras/:id/diagnostics (camera.manage) — 스트림 진단 화면(PRD R3.3)
#include <functional>
#include <string>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "ingest/camera_session_manager.h"
#include "nvrstore/recindex.h"

namespace nvr::server::ingest {

// server_latency: 그 카메라의 서버 내부 지연 분포, server_live_start: 라이브 시작 표본(R18.4, 둘 다 Media 가 준다).
// null 을 돌려주면 응답에 싣지 않는다. index 가 있으면 channels.record.last_segment_us(녹화 색인에 들어간 마지막 조각의 끝
// 시각, 없으면 null — S10)를 싣는다.
void registerRoutes(api::ApiServer& api, CameraSessionManager& sessions,
                    std::function<nlohmann::json(const std::string& camera_id)> server_latency = {},
                    std::function<nlohmann::json(const std::string& camera_id)> server_live_start = {},
                    nvr::store::RecIndex* index = nullptr);

}  // namespace nvr::server::ingest
