#include "api/core_routes.h"
#include "db/repos.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

// GET /users/{id}/effective?camera= (PRD R12.2 · R8.3) — 카메라별 실효 권한(비트)과 적용된 규칙(프로파일 · 범위 · 대상 ·
// allow · deny). camera 가 없으면 모든 카메라. 비활성 사용자는 권한이 없다(enabled:false, 모든 카메라 0).
void registerEffectiveRoutes(ApiServer& api, RouteContext& d) {
  api.route("GET", "/api/v1/users/:id/effective", "", [&d](const Request& req, Response& res,
                                                           const auth::Principal& p) {
    if (!contains(p.global, "user.manage") && !contains(p.global, "role.manage"))
      return sendError(res, 403, "forbidden", "권한이 없다: user.manage 또는 role.manage", {{"need", "user.manage"}});
    const std::string uid = req.path_params.at("id");
    if (!db::UserRepo(*d.db).get(uid)) return sendError(res, 404, "not_found", "사용자가 없다");
    std::vector<std::string> cams;
    if (req.has_param("camera")) {
      cams.push_back(req.get_param_value("camera"));
      if (!db::CameraRepo(*d.db).get(cams[0])) return sendError(res, 404, "not_found", "카메라가 없다");
    } else {
      for (const auto& c : db::CameraRepo(*d.db).list()) cams.push_back(c.id);
    }
    const auto target = d.auth->principalFor(uid);  // 비활성이면 nullopt
    json items = json::array();
    for (const auto& cam : cams) {
      json rules = json::array();
      uint32_t bits = 0;
      if (target) {
        bits = d.perms->cameraPerms(*target, cam);
        for (const auto& r : d.perms->matchingRules(*target, cam))
          rules.push_back({{"role", r.role},
                           {"scope", r.rule.scope},
                           {"target", r.rule.target},
                           {"allow", r.rule.allow},
                           {"deny", r.rule.deny}});
      }
      items.push_back({{"camera", cam}, {"perms", bits}, {"rules", rules}});
    }
    sendJson(res, 200, {{"user", uid}, {"enabled", target.has_value()}, {"items", items}});
  });
}

}  // namespace nvr::server::api
