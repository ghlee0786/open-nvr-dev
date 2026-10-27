#include "api/core_routes.h"

#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "app/config.h"
#include "db/repos.h"
#include "ingest/audio_policy.h"
#include "ingest/camera_session_manager.h"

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

// tls_fingerprint 의 표기를 고친다(checkCameraTransport). 인증 구성(product.profile=certified)은 평문 전송 카메라를
// 400 camera_transport_insecure 로 거부한다(V10).
std::optional<ingest::CameraFieldError> checkCamera(const RouteContext& d, dto::Camera& c) {
  if (c.name.empty() || c.host.empty()) return ingest::CameraFieldError{"bad_request", "name 과 host 가 필요하다"};
  if (c.rtsp_transport != "tcp" && c.rtsp_transport != "udp")
    return ingest::CameraFieldError{"bad_request", "rtsp_transport 는 tcp 또는 udp 여야 한다"};
  if (auto e = checkRecording(c.recording)) return ingest::CameraFieldError{"bad_request", *e};
  if (auto e = ingest::checkCameraSecurity(c)) return e;
  return ingest::checkCameraTransport(c, d.config && d.config->product.profile == "certified");
}

json cameraOut(const RouteContext& d, dto::Camera c, uint32_t perms) {
  c.password.clear();
  c.effective_perms = perms;
  c.groups = db::GroupRepo(*d.db).groupsOf(c.id);
  json out = c;
  // recording_state(PRD R12 GET /cameras) — SSE recording_state 는 오르내릴 때만 나오므로, 녹화가 시작된 뒤 접속한 클라이언트는
  // 이것이 없으면 타일이 계속 "녹화 상태 모름"이었다(2026-10-26 실 카메라 헤디드 시험). 녹화 채널이 받는 중이면 recording,
  // 녹화를 끈 카메라는 not_recording. 그 밖(연결 중 · 끊김)은 판정을 SSE(gap) 에 맡기고 싣지 않는다.
  if (!c.enabled || c.recording.mode == "off") {
    out["recording_state"] = "not_recording";
  } else if (d.sessions) {
    json diag = d.sessions->diagnostics(c.id);  // const 가 아니어야 없는 키에 [] 가 안전하다
    if (diag.is_object() && diag["channels"]["record"].value("state", "") == "streaming") out["recording_state"] = "recording";
  }
  return out;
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
              if (auto e = checkCamera(d, c)) return sendError(res, 400, e->code, e->message);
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
              if (auto e = checkCamera(d, c)) return sendError(res, 400, e->code, e->message);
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
              repo.updateFields(c->id, {{"recording", rec}});
              auditWrite(d, p, req, "camera.recording", c->id, json(rec).dump());
              sendJson(res, 200, rec);
            });
}

}  // namespace nvr::server::api
