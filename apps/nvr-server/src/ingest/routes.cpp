#include "ingest/routes.h"

namespace nvr::server::ingest {

void registerRoutes(api::ApiServer& api, CameraSessionManager& sessions) {
  api.route("GET", "/api/v1/cameras/:id/diagnostics", "camera.manage",
            [&sessions](const httplib::Request& req, httplib::Response& res, const auth::Principal&) {
              auto d = sessions.diagnostics(req.path_params.at("id"));
              if (d.is_null()) return api::sendError(res, 404, "not_found", "카메라가 없다");
              api::sendJson(res, 200, d);
            });
}

}  // namespace nvr::server::ingest
