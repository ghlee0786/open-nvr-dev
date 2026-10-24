#include "api/core_routes.h"

#include <algorithm>
#include <string>

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;

void registerAuditRoutes(ApiServer& api, RouteContext& d) {
  api.route("GET", "/api/v1/audit", "audit.view", [&d](const Request& req, Response& res, const auth::Principal&) {
    auto num = [&](const char* key, int64_t def) {
      return req.has_param(key) ? std::stoll(req.get_param_value(key)) : def;
    };
    int limit = static_cast<int>(std::clamp<int64_t>(num("limit", 1000), 1, 10000));
    sendJson(res, 200,
             d.audit->list(num("from", 0), num("to", 0), req.get_param_value("user"), req.get_param_value("action"),
                          limit));
  });
}

}  // namespace nvr::server::api
