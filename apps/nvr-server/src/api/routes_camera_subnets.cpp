#include <stdexcept>

#include "api/core_routes.h"
#include "onvif/camera_scope.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

// 카메라 검색 범위(R15 · R8.7): settings.camera_subnets {"subnets":[CIDR…], "ports":[포트…]}
void registerCameraSubnetRoutes(ApiServer& api, RouteContext& d) {
  api.route("GET", "/api/v1/system/camera-subnets", "system.config",
            [&d](const Request&, Response& res, const auth::Principal&) {
              sendJson(res, 200, onvif::loadCameraSubnets(*d.db));
            });

  // 목록 전체를 바꾼다(준 키만 — 빠진 키는 비운다). 틀린 CIDR · /0 · 범위 밖 포트는 400. 감사 camera_subnets.change.
  api.route("PUT", "/api/v1/system/camera-subnets", "system.config",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              onvif::CameraSubnets after;
              try {
                after = onvif::parseCameraSubnets(body(req));
              } catch (const std::invalid_argument& e) {
                return sendError(res, 400, "bad_request", e.what());
              }
              const json before = onvif::loadCameraSubnets(*d.db);
              onvif::saveCameraSubnets(*d.db, after);
              auth::AuditEvent e;
              e.action = "camera_subnets.change";
              e.category = "config";
              e.user_id = p.user_id;
              e.username = p.username;
              e.ip = req.remote_addr;
              e.target = "camera_subnets";
              e.detail = {{"before", before}, {"after", after}};
              d.audit->write(e);
              sendJson(res, 200, after);
            });
}

}  // namespace nvr::server::api
