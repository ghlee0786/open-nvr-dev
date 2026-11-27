#include "onvif/ptz.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "api/route_context.h"
#include "auth/audit_log.h"
#include "db/repos.h"
#include "nvrcore/time.h"

namespace nvr::server::onvif {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

struct Holder {
  std::string user_id, username;
  int priority = 50;
  int64_t last_us = 0;
};

struct PtzState {
  std::mutex mu;
  std::map<std::string, Holder> holders;  // 카메라 → 제어자
  PtzOptions opts;
  int64_t now() const { return opts.now_us ? opts.now_us() : nvr::nowUs(); }
};

int priorityOf(const auth::Principal& p) {
  if (p.profiles.empty()) return 50;
  int best = 0;
  for (const auto& r : p.profiles) best = std::max(best, r.ptz_priority);
  return best;
}

bool supported(const nvr::dto::Camera& c) {
  if (!c.services.is_object() || !c.services.contains("ptz") || !c.services["ptz"].is_string() ||
      c.services["ptz"].get<std::string>().empty())
    return false;
  const json caps = c.capabilities.is_object() ? c.capabilities.value("ptz", json()) : json();
  return caps.is_object() && caps.value("supported", false);
}

// 범위를 끝까지(제한 없음)로 두지 않았다 — 카메라에 내려보내기(P3) 전에는 이동 · 줌을 막는다
bool rangeLimited(const json& l) {
  if (!l.is_object()) return false;
  return l.value("pan", json{-180, 180}) != json{-180, 180} || l.value("tilt", json{-90, 90}) != json{-90, 90};
}

bool presetAllowed(const json& l, const std::string& token) {
  if (!l.is_object() || !l.contains("presets") || !l["presets"].is_array()) return true;  // null = 모두
  return std::find(l["presets"].begin(), l["presets"].end(), json(token)) != l["presets"].end();
}

json presetsOf(const nvr::dto::Camera& c) {
  json out = json::array();
  const json caps = c.capabilities.is_object() ? c.capabilities.value("ptz", json()) : json();
  if (!caps.is_object() || !caps.contains("presets") || !caps["presets"].is_array()) return out;
  for (const auto& p : caps["presets"])
    if (p.is_object() && presetAllowed(c.ptz_limits, p.value("token", "")))
      out.push_back({{"token", p.value("token", "")}, {"name", p.value("name", "")}});
  return out;
}

std::string speed(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.3f", v);
  return b;
}

// −1~1 숫자(없으면 0). 틀리면 false
bool velocity(const json& in, const char* key, double* out) {
  if (!in.contains(key)) return true;
  if (!in[key].is_number()) return false;
  *out = in[key].get<double>();
  return *out >= -1 && *out <= 1;
}

}  // namespace

void registerPtzRoutes(api::ApiServer& api, OnvifManager& mgr, auth::PermissionEvaluator& perms, PtzOptions opts) {
  auto st = std::make_shared<PtzState>();
  st->opts = std::move(opts);
  OnvifManager* m = &mgr;
  auth::PermissionEvaluator* pe = &perms;

  // 카메라를 찾고 PTZ 권한을 본다. 없으면 응답을 보내고 nullopt.
  auto camera = [m, pe](const Request& req, Response& res, const auth::Principal& p) -> std::optional<nvr::dto::Camera> {
    const auto id = req.path_params.at("id");
    auto cam = db::CameraRepo(m->database()).get(id);
    if (!cam) {
      api::sendError(res, 404, "not_found", "카메라가 없다");
      return std::nullopt;
    }
    if (!(pe->cameraPerms(p, id) & nvr::perm::PTZ)) {
      api::sendError(res, 403, "forbidden", "이 카메라의 PTZ 권한이 없다", {{"need", "PTZ"}});
      return std::nullopt;
    }
    return cam;
  };
  auto audit = [m](const Request& req, const auth::Principal& p, const std::string& action, const std::string& camera_id,
                   const std::string& result, const std::string& reason, json detail) {
    auth::AuditEvent e;
    e.action = action;
    e.user_id = p.user_id;
    e.username = p.username;
    e.ip = req.remote_addr;
    e.target = camera_id;
    e.result = result;
    e.reason = reason;
    e.detail = std::move(detail);
    m->audit(e);
  };

  api.route("GET", "/api/v1/cameras/:id/ptz", "", [st, camera](const Request& req, Response& res, const auth::Principal& p) {
    auto cam = camera(req, res, p);
    if (!cam) return;
    json out = {{"camera_id", cam->id}, {"supported", supported(*cam)}, {"presets", presetsOf(*cam)},
                {"limits", cam->ptz_limits},  {"controller", nullptr},       {"locked", false}};
    std::lock_guard lk(st->mu);
    if (auto it = st->holders.find(cam->id); it != st->holders.end() && st->now() - it->second.last_us < st->opts.session_us) {
      out["controller"] = {{"user", it->second.username}, {"priority", it->second.priority}};
      out["locked"] = it->second.user_id != p.user_id && priorityOf(p) <= it->second.priority;
    }
    api::sendJson(res, 200, out);
  });

  api.route("POST", "/api/v1/cameras/:id/ptz", "", [st, m, camera, audit](const Request& req, Response& res, const auth::Principal& p) {
    const json in = api::body(req);
    const std::string action = in.is_object() ? in.value("action", "") : "";
    double pan = 0, tilt = 0, zoom = 0;
    std::string preset;
    if (action == "move") {
      if (!velocity(in, "pan", &pan) || !velocity(in, "tilt", &tilt))
        return api::sendError(res, 400, "bad_request", "pan · tilt 는 −1~1 의 속도다", {{"field", "pan"}});
    } else if (action == "zoom") {
      if (!velocity(in, "zoom", &zoom)) return api::sendError(res, 400, "bad_request", "zoom 은 −1~1 의 속도다", {{"field", "zoom"}});
    } else if (action == "preset") {
      preset = in.contains("preset") && in["preset"].is_string() ? in["preset"].get<std::string>() : "";
      if (preset.empty() || preset.size() > 64)
        return api::sendError(res, 400, "bad_request", "preset 은 1~64바이트 프리셋 token 이다", {{"field", "preset"}});
    } else if (action != "stop" && action != "home") {
      return api::sendError(res, 400, "bad_request", "action 은 move · zoom · stop · home · preset 이다", {{"field", "action"}});
    }
    auto cam = camera(req, res, p);
    if (!cam) return;
    if (!supported(*cam)) return api::sendError(res, 400, "unsupported", "PTZ 가 없는 카메라다", {{"what", "ptz"}});

    // 제한(R15) — 카메라에 보내기 전에 거절하고 감사
    std::string limit;
    if ((action == "move" || action == "zoom") && rangeLimited(cam->ptz_limits)) limit = "move_not_allowed";
    if (action == "preset" && !presetAllowed(cam->ptz_limits, preset)) limit = "preset_not_allowed";
    if (!limit.empty()) {
      audit(req, p, "ptz.limit_violation", cam->id, "denied", limit, {{"action", action}, {"preset", preset}});
      return api::sendError(res, 403, "forbidden",
                            limit == "preset_not_allowed" ? "허용하지 않은 프리셋이다" : "이 카메라는 범위 제한 때문에 프리셋 이동만 한다",
                            {{"reason", limit}});
    }

    // 제어 세션 — 쥔 사람이 있고 내가 더 높지 않으면 409
    const int mine = priorityOf(p);
    std::string preempted;
    bool fresh = true;
    {
      std::lock_guard lk(st->mu);
      const int64_t now = st->now();
      auto it = st->holders.find(cam->id);
      const bool live = it != st->holders.end() && now - it->second.last_us < st->opts.session_us;
      if (live && it->second.user_id != p.user_id) {
        if (mine <= it->second.priority) {
          const json controller = {{"user", it->second.username}, {"priority", it->second.priority}};
          audit(req, p, "ptz.session", cam->id, "denied", "conflict", {{"controller", controller}});
          return api::sendError(res, 409, "conflict", "다른 사용자가 PTZ 를 제어 중이다", {{"controller", controller}});
        }
        preempted = it->second.username;
      }
      fresh = !(live && it->second.user_id == p.user_id);
      st->holders[cam->id] = {p.user_id, p.username, mine, now};
    }
    if (fresh) {
      json detail = {{"event", "start"}, {"priority", mine}};
      if (!preempted.empty()) detail["preempted"] = preempted;
      audit(req, p, "ptz.session", cam->id, "ok", "", detail);
    }

    const std::string profile = xmlEscape(cam->record_profile.empty() ? cam->live_profile : cam->record_profile);
    const std::string tok = "<tptz:ProfileToken>" + profile + "</tptz:ProfileToken>";
    std::string xml;
    if (action == "move")
      xml = "<tptz:ContinuousMove>" + tok + "<tptz:Velocity><tt:PanTilt x=\"" + speed(pan) + "\" y=\"" + speed(tilt) +
            "\"/></tptz:Velocity><tptz:Timeout>PT1S</tptz:Timeout></tptz:ContinuousMove>";
    else if (action == "zoom")
      xml = "<tptz:ContinuousMove>" + tok + "<tptz:Velocity><tt:Zoom x=\"" + speed(zoom) +
            "\"/></tptz:Velocity><tptz:Timeout>PT1S</tptz:Timeout></tptz:ContinuousMove>";
    else if (action == "stop")
      xml = "<tptz:Stop>" + tok + "<tptz:PanTilt>true</tptz:PanTilt><tptz:Zoom>true</tptz:Zoom></tptz:Stop>";
    else if (action == "home")
      xml = "<tptz:GotoHomePosition>" + tok + "</tptz:GotoHomePosition>";
    else
      xml = "<tptz:GotoPreset>" + tok + "<tptz:PresetToken>" + xmlEscape(preset) + "</tptz:PresetToken></tptz:GotoPreset>";
    const std::string reason = m->ptzCall(*cam, xml);
    if (action == "preset") audit(req, p, "ptz.preset", cam->id, reason.empty() ? "ok" : "failed", reason, {{"preset", preset}});
    if (!reason.empty()) return api::sendError(res, 502, "camera_failed", "카메라가 PTZ 명령을 받지 않았다", {{"reason", reason}});
    api::sendJson(res, 200, {{"ok", true}, {"controller", {{"user", p.username}, {"priority", mine}}}});
  });
}

}  // namespace nvr::server::onvif
