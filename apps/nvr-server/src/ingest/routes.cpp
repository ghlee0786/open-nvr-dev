#include "ingest/routes.h"

namespace nvr::server::ingest {

void registerRoutes(api::ApiServer& api, CameraSessionManager& sessions,
                    std::function<nlohmann::json(const std::string& camera_id)> server_latency,
                    std::function<nlohmann::json(const std::string& camera_id)> server_live_start) {
  api.route("GET", "/api/v1/cameras/:id/diagnostics", "camera.manage",
            [&sessions, server_latency, server_live_start](const httplib::Request& req, httplib::Response& res, const auth::Principal&) {
              const std::string& id = req.path_params.at("id");
              auto d = sessions.diagnostics(id);
              if (d.is_null()) return api::sendError(res, 404, "not_found", "카메라가 없다");
              if (server_latency)
                if (auto l = server_latency(id); !l.is_null()) d["server_latency"] = std::move(l);
              if (server_live_start)
                if (auto l = server_live_start(id); !l.is_null()) d["server_live_start"] = std::move(l);
              api::sendJson(res, 200, d);
            });
}

}  // namespace nvr::server::ingest
