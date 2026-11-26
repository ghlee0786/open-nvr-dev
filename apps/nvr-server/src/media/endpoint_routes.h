#pragma once
// GET /api/v1/cameras/:id/media-endpoint?mode=live|playback&from=&to= (PRD R19.5 · R19.9)
//   → {"endpoints":[{"url","node_id","from_us","to_us"}],"ticket"}
// 1단계는 자기 Media 주소 하나를 주고, 권한(LIVE/PLAYBACK)과 재생 시간 제한을 반영한 티켓을 발급한다.
#include <functional>
#include <string>

#include "api/api_server.h"
#include "auth/auth.h"
#include "media/ticket.h"

namespace nvr::server::media {

struct EndpointOptions {
  std::string media_url;  // "tls://<자기 주소>:7081"
  std::string node_id;
  // 있으면 media_url 대신 요청마다 이 주소를 준다(app/media_address.h).
  std::function<std::string(const httplib::Request&)> media_url_for;
  // 지금 perm_epoch — 티켓의 rv(결정 Q). 없으면 rv 를 싣지 않아 받는 쪽이 늘 지금 권한으로 다시 판정한다.
  std::function<int64_t()> perm_epoch;
};

void registerEndpointRoutes(api::ApiServer& api, auth::PermissionEvaluator& perms, ITicketKeys& keys,
                            EndpointOptions opts);

}  // namespace nvr::server::media
