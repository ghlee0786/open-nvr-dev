#include "api/core_routes.h"
#include "nvrcore/uuid.h"
#include "nvrstore/event_index.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

// GET /events/{id}(PRD R12.2) — 이벤트 한 건. 카메라 이벤트는 그 카메라의 EVENT 권한, 카메라가 없는 시스템 이벤트는
// system.config. id 는 UUID 만 받는다(/events/stream 은 SSE 가 먼저 등록한다).
void registerEventGetRoutes(ApiServer& api, RouteContext& d) {
  api.route("GET", "/api/v1/events/:id", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    const std::string id = req.path_params.at("id");
    if (!d.events || !nvr::Uuid::parse(id)) return sendError(res, 404, "not_found", "이벤트가 없다");
    const auto ev = d.events->byId(id);
    if (!ev) return sendError(res, 404, "not_found", "이벤트가 없다");
    const bool system_event = ev->camera_id.empty();
    if (system_event ? !contains(p.global, "system.config")
                     : !(d.perms->cameraPerms(p, ev->camera_id) & nvr::perm::EVENT))
      return sendError(res, 403, "forbidden", "이 이벤트를 볼 권한이 없다",
                       {{"need", system_event ? "system.config" : "EVENT"}});
    sendJson(res, 200, json(*ev));
  });
}

}  // namespace nvr::server::api
