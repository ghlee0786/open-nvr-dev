#include "api/core_routes.h"

#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "db/repos.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;
namespace dto = nvr::dto;

namespace {

std::optional<std::string> checkRecording(const dto::RecordingSettings& r) {
  if (r.segment_seconds < 1 || r.segment_seconds > 60) return "segment_seconds 는 1~60 이어야 한다";
  if (r.cipher_suite != "ARIA256-GCM" && r.cipher_suite != "LEA256-GCM")
    return "cipher_suite 는 ARIA256-GCM 또는 LEA256-GCM 이어야 한다";
  if (!contains({"continuous", "schedule", "event", "off"}, r.mode))
    return "mode 는 continuous|schedule|event|off 중 하나여야 한다";
  return std::nullopt;
}

std::optional<std::string> checkCamera(const dto::Camera& c) {
  if (c.name.empty() || c.host.empty()) return "name 과 host 가 필요하다";
  if (c.rtsp_transport != "tcp" && c.rtsp_transport != "udp") return "rtsp_transport 는 tcp 또는 udp 여야 한다";
  return checkRecording(c.recording);
}

json cameraOut(const RouteContext& d, dto::Camera c, uint32_t perms) {
  c.password.clear();
  c.effective_perms = perms;
  c.groups = db::GroupRepo(*d.db).groupsOf(c.id);
  return c;
}

// 입력 비밀번호를 감싼다. 비어 있으면 저장된 값을 그대로 둔다(nullopt).
std::optional<std::vector<uint8_t>> sealPassword(const RouteContext& d, const dto::Camera& c) {
  if (c.password.empty()) return std::nullopt;
  if (!d.secrets) throw std::runtime_error("카메라 비밀번호를 감쌀 ISecretBox 가 없다");
  std::span<const uint8_t> plain(reinterpret_cast<const uint8_t*>(c.password.data()), c.password.size());
  return d.secrets->seal("nvr-cred|" + c.id, plain);
}

}  // namespace

void registerCameraRoutes(ApiServer& api, RouteContext& d) {
  api.route("GET", "/api/v1/cameras", "", [&d](const Request&, Response& res, const auth::Principal& p) {
    json out = json::array();
    for (auto& c : db::CameraRepo(*d.db).list())
      if (uint32_t perms = d.perms->cameraPerms(p, c.id)) out.push_back(cameraOut(d, std::move(c), perms));
    sendJson(res, 200, out);
  });

  api.route("GET", "/api/v1/cameras/:id", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    auto c = db::CameraRepo(*d.db).get(req.path_params.at("id"));
    uint32_t perms = c ? d.perms->cameraPerms(p, c->id) : 0;
    // 권한 없는 카메라는 있는지도 드러내지 않는다.
    if (!perms) return sendError(res, 404, "not_found", "카메라가 없다");
    sendJson(res, 200, cameraOut(d, std::move(*c), perms));
  });

  api.route("POST", "/api/v1/cameras", "camera.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              auto c = body(req).get<dto::Camera>();
              if (c.id.empty()) {
                c.id = newId();
              } else if (auto u = nvr::Uuid::parse(c.id)) {
                c.id = u->str();
              } else {
                return sendError(res, 400, "bad_request", "id 는 UUID 여야 한다");
              }
              if (auto e = checkCamera(c)) return sendError(res, 400, "bad_request", *e);
              db::CameraRepo repo(*d.db);
              if (repo.get(c.id)) return sendError(res, 409, "conflict", "이미 있는 카메라 id 다");
              repo.put(c, sealPassword(d, c));
              auditWrite(d, p, req, "camera.create", c.id, c.name);
              sendJson(res, 201, cameraOut(d, *repo.get(c.id), d.perms->cameraPerms(p, c.id)));
            });

  api.route("PUT", "/api/v1/cameras/:id", "camera.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::CameraRepo repo(*d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "카메라가 없다");
              auto c = merged(*old, body(req));
              c.id = old->id;
              if (auto e = checkCamera(c)) return sendError(res, 400, "bad_request", *e);
              repo.put(c, sealPassword(d, c));
              auditWrite(d, p, req, "camera.update", c.id, c.password.empty() ? "" : "password");
              sendJson(res, 200, cameraOut(d, *repo.get(c.id), d.perms->cameraPerms(p, c.id)));
            });

  api.route("DELETE", "/api/v1/cameras/:id", "camera.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::CameraRepo repo(*d.db);
              auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "카메라가 없다");
              repo.remove(id);
              auditWrite(d, p, req, "camera.delete", id);
              ok(res);
            });

  api.route("GET", "/api/v1/cameras/:id/recording", "camera.manage",
            [&d](const Request& req, Response& res, const auth::Principal&) {
              auto c = db::CameraRepo(*d.db).get(req.path_params.at("id"));
              if (!c) return sendError(res, 404, "not_found", "카메라가 없다");
              sendJson(res, 200, c->recording);
            });

  api.route("PUT", "/api/v1/cameras/:id/recording", "camera.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::CameraRepo repo(*d.db);
              auto c = repo.get(req.path_params.at("id"));
              if (!c) return sendError(res, 404, "not_found", "카메라가 없다");
              auto rec = merged(c->recording, body(req));
              if (auto e = checkRecording(rec)) return sendError(res, 400, "bad_request", *e);
              repo.updateFields(c->id, {{"recording", rec}});
              auditWrite(d, p, req, "camera.recording", c->id, json(rec).dump());
              sendJson(res, 200, rec);
            });
}

}  // namespace nvr::server::api
