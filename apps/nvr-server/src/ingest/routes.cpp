#include "ingest/routes.h"

#include <limits>

namespace nvr::server::ingest {

void registerRoutes(api::ApiServer& api, CameraSessionManager& sessions,
                    std::function<nlohmann::json(const std::string& camera_id)> server_latency,
                    std::function<nlohmann::json(const std::string& camera_id)> server_live_start, nvr::store::RecIndex* index) {
  api.route("GET", "/api/v1/cameras/:id/diagnostics", "camera.manage",
            [&sessions, server_latency, server_live_start, index](const httplib::Request& req, httplib::Response& res,
                                                                  const auth::Principal&) {
              const std::string id = req.path_params.at("id");
              auto d = sessions.diagnostics(id);
              if (d.is_null()) return api::sendError(res, 404, "not_found", "카메라가 없다");
              if (server_latency)
                if (auto l = server_latency(id); !l.is_null()) d["server_latency"] = std::move(l);
              if (server_live_start)
                if (auto l = server_live_start(id); !l.is_null()) d["server_live_start"] = std::move(l);
              // 마지막 녹화 조각(녹화는 stream 0) — 세그먼트는 닫힐 때 색인에 들어가므로 그 끝 시각이 「n초 전 닫힘」 이다.
              if (index) {
                const auto last = index->segmentAtOrBefore(id, 0, std::numeric_limits<int64_t>::max());
                d["channels"]["record"]["last_segment_us"] = last ? nlohmann::json(last->end_us) : nlohmann::json(nullptr);
              }
              api::sendJson(res, 200, d);
            });
}

}  // namespace nvr::server::ingest
