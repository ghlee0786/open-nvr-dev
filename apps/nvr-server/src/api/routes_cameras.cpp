#include "api/core_routes.h"

#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "db/repos.h"
#include "ingest/audio_policy.h"
#include "ingest/session_budget.h"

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

std::optional<ingest::CameraFieldError> checkCamera(const dto::Camera& c) {
  if (c.name.empty() || c.host.empty()) return ingest::CameraFieldError{"bad_request", "name 과 host 가 필요하다"};
  if (c.rtsp_transport != "tcp" && c.rtsp_transport != "udp")
    return ingest::CameraFieldError{"bad_request", "rtsp_transport 는 tcp 또는 udp 여야 한다"};
  if (auto e = checkRecording(c.recording)) return ingest::CameraFieldError{"bad_request", *e};
  return ingest::checkCameraSecurity(c);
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

// 카메라를 저장하고 보안 필드 변경을 감사한다. 오디오 정책이 바뀌면 AUDIO 실효 권한이 바뀌므로 같은 트랜잭션에서
// perm_epoch 를 올리고 커밋 뒤 접속 중인 사용자를 다시 평가하게 한다(R8.8 · R8.10).
void saveCamera(const RouteContext& d, const auth::Principal& p, const Request& req, const dto::Camera* old,
                const dto::Camera& c) {
  auto audits = ingest::cameraSecurityAudits(old, c);
  const bool perms_changed = ingest::changesPermissions(audits);
  d.db->transaction([&](db::Database&) {
    db::CameraRepo(*d.db).put(c, sealPassword(d, c));
    if (perms_changed) d.auth->bumpPermEpoch();
  });
  ingest::writeCameraSecurityAudits(*d.audit, std::move(audits), p.user_id, p.username, req.remote_addr);
  if (perms_changed) d.auth->notifyPrincipalChanged(d.auth->activeUsers());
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
              if (auto e = checkCamera(c)) return sendError(res, 400, e->code, e->message);
              db::CameraRepo repo(*d.db);
              if (repo.get(c.id)) return sendError(res, 409, "conflict", "이미 있는 카메라 id 다");
              saveCamera(d, p, req, nullptr, c);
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
              if (auto e = checkCamera(c)) return sendError(res, 400, e->code, e->message);
              // 카메라 전체 저장으로도 이중 녹화를 켤 수 있으므로 녹화 설정 저장과 같은 예산 검사를 한다(R20.2).
              // 한도는 같은 저장에서 바꾼 max_sessions 를 쓰고, 켜는지는 저장 전 녹화 설정과 비교한다.
              dto::Camera before = c;
              before.recording = old->recording;
              if (auto b = ingest::checkSessionBudget(before, c.recording, 0); !b.ok)
                return sendError(res, 409, "session_budget", "카메라 세션 예산을 넘는 녹화 설정이다",
                                 {{"max_sessions", b.max_sessions}, {"needed", b.needed}});
              saveCamera(d, p, req, &*old, c);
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
              // 피어 세션 수(하트비트 camera_sessions)는 이중화 조립이 넘겨 줄 때까지 0(단일 구성)이다.
              if (auto b = ingest::checkSessionBudget(*c, rec, 0); !b.ok)
                return sendError(res, 409, "session_budget", "카메라 세션 예산을 넘는 녹화 설정이다",
                                 {{"max_sessions", b.max_sessions}, {"needed", b.needed}});
              repo.updateFields(c->id, {{"recording", rec}});
              auditWrite(d, p, req, "camera.recording", c->id, json(rec).dump());
              sendJson(res, 200, rec);
            });
}

}  // namespace nvr::server::api
