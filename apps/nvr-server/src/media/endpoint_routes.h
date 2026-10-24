#pragma once
// GET /api/v1/cameras/:id/media-endpoint?mode=live|playback&from=&to= (PRD R19.5 · R19.9)
//   → {"endpoints":[{"url","node_id","from_us","to_us"}],"ticket"}
// 1단계는 자기 Media 주소 하나를 주고, 권한(LIVE/PLAYBACK)과 재생 시간 제한을 반영한 티켓을 발급한다.
#include <string>

#include "api/api_server.h"
#include "auth/auth.h"
#include "media/ticket.h"

namespace nvr::server::media {

struct EndpointOptions {
  std::string media_url;  // "tls://<자기 주소>:7081"
  std::string node_id;
};

void registerEndpointRoutes(api::ApiServer& api, auth::PermissionEvaluator& perms, ITicketKeys& keys,
                            EndpointOptions opts);

}  // namespace nvr::server::media
