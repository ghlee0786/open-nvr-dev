#pragma once
// 수집 REST(계약 7): GET /api/v1/cameras/:id/diagnostics (camera.manage) — 스트림 진단 화면(PRD R3.3)
#include "api/api_server.h"
#include "ingest/camera_session_manager.h"
#include "nvrstore/recindex.h"

namespace nvr::server::ingest {

// index 가 있으면 channels.record.last_segment_us(녹화 색인에 들어간 마지막 조각의 끝 시각, 없으면 null — S10)를 싣는다.
void registerRoutes(api::ApiServer& api, CameraSessionManager& sessions, nvr::store::RecIndex* index = nullptr);

}  // namespace nvr::server::ingest
