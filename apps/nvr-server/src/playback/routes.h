#pragma once
// 재생 REST(계약 8, PRD R12): GET /api/v1/recordings/timeline · /recordings/calendar · /events, POST /events/:id/ack.
// 카메라마다 권한으로 거르고(타임라인 · 달력 PLAYBACK, 이벤트 EVENT), 재생 시간 제한 이전 구간은 잘라 낸다.
#include "api/api_server.h"
#include "auth/auth.h"
#include "nvrstore/recindex.h"

namespace nvr::server::playback {

void registerRoutes(api::ApiServer& api, nvr::store::RecIndex& index, auth::PermissionEvaluator& perms);

}  // namespace nvr::server::playback
